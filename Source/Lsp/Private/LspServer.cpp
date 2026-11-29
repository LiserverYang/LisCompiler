/**
 * Copyright 2026, LiserverYang. All rights reserved.
 * MIT License.
 */

#include "LspServer.hpp"

#include "Analysiser/SymbolTable.hpp"
#include "Core/ModuleUtils.hpp"
#include "Core/TargetInit.hpp"
#include "IR/HIRBuilder.hpp"
#include "IR/HIRSemanticAnalyzer.hpp"
#include "IR/MIRBorrowCheck.hpp"
#include "IR/MIRBuilder.hpp"
#include "Lexer/Lexer.hpp"
#include "Logger/Logger.hpp"
#include "Parser/Parser.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <iostream>
#include <set>
#include <string_view>

namespace fs = std::filesystem;

// ── URI ↔ path ──────────────────────────────────────────────────────────────

std::string LspServer::uriToPath(const std::string &uri)
{
    std::string p = uri;
    // file:///C:/dir/file.lis → C:/dir/file.lis ; file:///home/x → /home/x
    if (p.starts_with("file://")) p.erase(0, 7);
    // Percent-decode.
    std::string out;
    for (size_t i = 0; i < p.size(); ++i)
    {
        if (p[i] == '%' && i + 2 < p.size() && std::isxdigit((unsigned char)p[i + 1]) && std::isxdigit((unsigned char)p[i + 2]))
        {
            out += (char)std::stoi(p.substr(i + 1, 2), nullptr, 16);
            i += 2;
        }
        else
        {
            out += p[i];
        }
    }
#ifdef _WIN32
    // VS Code can send the drive colon as %3A. Decode before checking it.
    if (out.size() >= 3 && out[0] == '/' && std::isalpha(static_cast<unsigned char>(out[1])) && out[2] == ':')
        out.erase(0, 1);
    else if (!out.empty() && out[0] != '/')
        out.insert(0, "//");
#endif
    return out;
}

std::string LspServer::pathToUri(const std::string &path)
{
    std::string p = path;
    for (auto &c : p)
        if (c == '\\') c = '/';
    // Defensive: collapse a duplicated drive prefix ("F:/F:/x" → "F:/x") that
    // a broken upstream path construction may produce.
    if (p.size() >= 6 && std::isalpha((unsigned char)p[0]) && p[1] == ':'
        && p[2] == '/' && std::isalpha((unsigned char)p[3]) && p[4] == ':' && p[5] == '/')
        p = p.substr(3);
    if (!fs::path(p).is_absolute())
        p = fs::absolute(p).generic_string();
    std::string uri = "file://";
#ifdef _WIN32
    if (p.starts_with("//"))
        p.erase(0, 2);
    else if (!p.starts_with('/'))
        uri += '/';
#endif
    constexpr char hex[] = "0123456789ABCDEF";
    for (unsigned char c : p)
    {
        if (c < 128 && (std::isalnum(c) || c == '/' || c == ':' || c == '-' || c == '_' || c == '.' || c == '~'))
            uri += static_cast<char>(c);
        else
        {
            uri += '%';
            uri += hex[c >> 4];
            uri += hex[c & 15];
        }
    }
    return uri;
}

// ── pretty names ─────────────────────────────────────────────────────────────

std::string LspServer::prettyName(const std::string &s)
{
    // Strip the module prefix from every identifier token: "math$max" → "max",
    // "math$Option$i32" → "Option$i32" (the mono suffix stays). `$` is not a
    // legal source character, so a token containing it is internal.
    std::string out;
    for (size_t i = 0; i < s.size();)
    {
        char c = s[i];
        if (std::isalpha((unsigned char)c) || c == '_')
        {
            size_t j = i;
            while (j < s.size() && (std::isalnum((unsigned char)s[j]) || s[j] == '_' || s[j] == '$'))
                ++j;
            std::string tok = s.substr(i, j - i);
            size_t dollar = tok.find('$');
            if (dollar != std::string::npos)
                tok = tok.substr(dollar + 1);
            out += tok;
            i = j;
        }
        else
        {
            out += c;
            ++i;
        }
    }
    return out;
}

// ── ctor / document sync ─────────────────────────────────────────────────────

LspServer::LspServer(std::string stdLibDir, std::function<void(llvm::json::Object)> publish)
    : stdLibDir_(std::move(stdLibDir)), publish_(std::move(publish)), worker_(&LspServer::analyzeDocuments, this)
{
}

LspServer::~LspServer()
{
    shutdown();
    worker_.join();
}

void LspServer::shutdown()
{
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    pendingWork_.notify_one();
}

void LspServer::openDocument(const std::string &uri, std::string text, std::optional<int64_t> version)
{
    std::lock_guard lock(mutex_);
    documents_.insert_or_assign(uri, Document{.text = std::move(text), .version = version, .revision = ++nextRevision_, .pending = true});
    pendingWork_.notify_one();
}

void LspServer::changeDocument(const std::string &uri, std::string text, std::optional<int64_t> version)
{
    std::lock_guard lock(mutex_);
    if (auto it = documents_.find(uri); it != documents_.end())
    {
        auto &doc = it->second;
        doc.text = std::move(text);
        doc.version = version;
        doc.revision = ++nextRevision_;
        doc.pending = true;
        pendingWork_.notify_one();
    }
}

void LspServer::closeDocument(const std::string &uri)
{
    std::lock_guard lock(mutex_);
    documents_.erase(uri);
}

// ── compile driver ───────────────────────────────────────────────────────────

void LspServer::analyzeDocuments()
{
    std::unique_lock lock(mutex_);
    while (!stopping_)
    {
        auto next = documents_.end();
        for (auto it = documents_.begin(); it != documents_.end(); ++it)
            if (it->second.pending && (next == documents_.end() || it->second.revision < next->second.revision))
                next = it;
        if (next == documents_.end())
        {
            pendingWork_.wait(lock);
            continue;
        }

        auto &[uri, document] = *next;
        std::string jobUri = uri;
        std::string text = document.text;
        size_t revision = document.revision;
        document.pending = false;
        lock.unlock();
        analyze(jobUri, text, revision);
        lock.lock();
    }
}

bool LspServer::isCurrent(const std::string &uri, size_t revision)
{
    std::lock_guard lock(mutex_);
    const auto doc = documents_.find(uri);
    return !stopping_ && doc != documents_.end() && doc->second.revision == revision;
}

static std::string parentDir(const std::string &path)
{
    fs::path p(path);
    fs::path dir = p.parent_path();
    return dir.empty() ? "." : dir.string();
}

static bool isWord(char c)
{
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

static std::string_view lineAt(std::string_view text, size_t line)
{
    while (line--)
    {
        size_t end = text.find('\n');
        if (end == std::string_view::npos) return {};
        text.remove_prefix(end + 1);
    }
    return text.substr(0, text.find_first_of("\r\n"));
}

static size_t utf8Width(unsigned char c)
{
    return c < 0x80 ? 1 : c < 0xE0 ? 2
                      : c < 0xF0   ? 3
                                   : 4;
}

static size_t utf16Column(std::string_view line, size_t byteColumn)
{
    size_t column = 0;
    for (size_t i = 0; i < std::min(byteColumn, line.size());)
    {
        const size_t width = utf8Width(line[i]);
        i += width;
        column += width == 4 ? 2 : 1;
    }
    return column;
}

static size_t byteColumn(std::string_view line, size_t character)
{
    size_t i = 0;
    for (size_t column = 0; i < line.size() && column < character;)
    {
        const size_t width = utf8Width(line[i]);
        i += width;
        column += width == 4 ? 2 : 1;
    }
    return std::min(i, line.size());
}

static size_t byteOffset(const std::string &text, size_t line, size_t character)
{
    const auto view = lineAt(text, line);
    return view.data() ? static_cast<size_t>(view.data() - text.data()) + byteColumn(view, character) : text.size();
}

llvm::json::Object LspServer::makeRange(size_t line, size_t col, size_t length)
{
    // 1-based line/col → 0-based LSP Position; guard zero (module-level
    // diagnostics carry 0:0).
    size_t l = line > 0 ? line - 1 : 0;
    size_t c = col > 0 ? col - 1 : 0;
    llvm::json::Object start{{"line", l}, {"character", c}};
    llvm::json::Object end{{"line", l}, {"character", c + length}};
    return llvm::json::Object{{"start", std::move(start)}, {"end", std::move(end)}};
}

void LspServer::analyze(const std::string &uri, const std::string &text, size_t revision)
{
    std::string path = uriToPath(uri);

    auto context = std::make_shared<Context>();
    context->args->setArg("filePath", path);
    // Search order mirrors CompilePipeline: the stdlib FIRST (a user file must
    // not shadow a stdlib module), then the document's directory.
    context->searchPaths.push_back(stdLibDir_);
    context->searchPaths.push_back(parentDir(path));
    // Same directory = the unsafe-core boundary (heap primitives + raw-pointer
    // ops are stdlib-only), so stdlib modules are not misreported.
    context->stdLibDirs.push_back(stdLibDir_);

    context->filePath = path;
    context->fileValue = text;
    static const auto target = resolveTarget("", "", "");
    context->targetTriple = target.triple;
    context->dataLayout = target.dataLayout;

    // Use the non-exiting entry points for the same analysis as lisc.
    Logger::BeginCapture();
    std::string analysisError;
    std::optional<Index> index;
    try
    {
        Lexer(context).run();
        Parser(context).parseAll();
        if (Logger::GetErrorCount() == 0 && isCurrent(uri, revision))
        {
            HIRBuilder(context).run();
            HIRSemanticAnalyzer sema(context);
            sema.visit(context->hirProgram.get());
            if (isCurrent(uri, revision))
                index = buildIndex(*context, uri);
        }
        if (Logger::GetErrorCount() == 0 && isCurrent(uri, revision))
        {
            MIRBuilder mir(context);
            context->mirProgram = std::make_unique<MIRProgram>(mir.buildProgram(context->hirProgram.get()));
            if (Logger::GetErrorCount() == 0 && isCurrent(uri, revision))
                MIRBorrowCheck(context).check();
        }
    }
    catch (const std::exception &error)
    {
        std::cerr << "lisls: editor analysis failed: " << error.what() << '\n';
        analysisError = "Lis analysis failed. Edit the file to retry or see the Lis Language Server output.";
    }
    std::vector<Logger::Captured> captured = Logger::EndCapture();
    if (!isCurrent(uri, revision))
        return;
    if (!analysisError.empty())
        captured.push_back({Logger::LogLevel::ERROR, path, analysisError, 1, 1, 0, 0});

    llvm::json::Array diags;
    for (const auto &c : captured)
    {
        // This notification belongs to the requested document. Compare paths
        // so percent-escaped filenames still receive their diagnostics.
        if (fs::path(c.codePath).lexically_normal() != fs::path(path).lexically_normal())
            continue;
        llvm::json::Object d{
            {"range", [&]
                {
                    const auto line = c.line ? lineAt(text, c.line - 1) : std::string_view{};
                    const size_t begin = c.col > 0 ? c.col - 1 : 0;
                    const size_t start = utf16Column(line, begin);
                    return makeRange(c.line, start + 1, utf16Column(line, begin + c.length) - start);
                }()},
            {"severity", c.level == Logger::LogLevel::ERROR ? 1 : c.level == Logger::LogLevel::WARNING ? 2
                                                                                                       : 3},
            {"message", c.msg},
            {"source", "lisc"},
        };
        if (c.errorId != 0)
            d["code"] = "E" + std::to_string(c.errorId);
        diags.push_back(std::move(d));
    }

    std::lock_guard lock(mutex_);
    const auto doc = documents_.find(uri);
    if (stopping_ || doc == documents_.end() || doc->second.revision != revision)
        return;
    if (index)
    {
        doc->second.index = std::move(*index);
        doc->second.indexedText = text;
        doc->second.indexedRevision = revision;
    }
    llvm::json::Object payload{{"uri", uri}, {"diagnostics", std::move(diags)}};
    if (auto version = doc->second.version)
        payload["version"] = *version;
    publish_(std::move(payload));
}

// ── symbol index ─────────────────────────────────────────────────────────────
//
// Keep only strings and source positions in the published index. Requests can
// read it while the compiler builds a new HIR tree on the analysis thread.

static std::string sourceType(const Type &type)
{
    auto join = [](const auto &types)
    {
        std::string names;
        for (const auto &arg : types)
        {
            if (!names.empty()) names += ", ";
            names += sourceType(*arg);
        }
        return names;
    };
    if (const auto *prim = dynamic_cast<const PrimitiveType *>(&type))
    {
        if (prim->isInteger())
            return "i" + std::to_string(prim->integerBitWidth());
        if (prim->isFloat())
            return prim->getPrimKind() == PrimitiveType::PrimKind::F32 ? "f32" : "f64";
    }
    if (const auto *ref = dynamic_cast<const ReferenceType *>(&type))
    {
        if (ref->isCStr()) return "CStr";
        return (ref->isMutableRef() ? "&mut " : "&") + sourceType(*ref->getBaseType());
    }
    if (const auto *ptr = dynamic_cast<const PointerType *>(&type))
        return (ptr->isMutablePtr() ? "*mut " : "*") + sourceType(*ptr->getBaseType());
    if (const auto *array = dynamic_cast<const ArrayType *>(&type))
        return "[" + sourceType(*array->getElementType()) + "; " + std::to_string(array->getSize()) + "]";
    if (const auto *custom = dynamic_cast<const CustomType *>(&type))
    {
        const auto &args = custom->isInstantiated() ? custom->getGenericArgs() : custom->getGenericParams();
        std::string name = displayName(custom->getOriginName());
        return args.empty() ? name : name + "<" + join(args) + ">";
    }
    if (const auto *fn = dynamic_cast<const FunctionType *>(&type))
    {
        std::string params = join(fn->getParams());
        if (fn->isVarArg())
            params += params.empty() ? "..." : ", ...";
        return "fn(" + params + ") -> " + sourceType(*fn->getReturnType());
    }
    return type.toString();
}

std::vector<LspServer::Member> LspServer::memberCompletions(std::shared_ptr<Type> type)
{
    while (auto ref = std::dynamic_pointer_cast<ReferenceType>(type))
        type = ref->getBaseType();
    auto aggregate = std::dynamic_pointer_cast<CustomType>(type);
    if (!aggregate)
        return {};

    std::vector<Member> members;
    for (const auto &field : aggregate->getFields())
        if (field.isPublic)
            members.push_back({field.name, field.type ? prettyName(field.type->toString()) : "", 5});
    for (const auto &method : aggregate->getMethods())
    {
        if (method.isStatic)
            continue;
        std::string signature = "(";
        for (size_t i = 1; i < method.params.size(); ++i)
        {
            if (i > 1) signature += ", ";
            signature += method.params[i].name;
            if (const auto &type = method.params[i].type)
                signature += ": " + prettyName(type->toString());
        }
        signature += ')';
        if (method.returnType)
            signature += " -> " + prettyName(method.returnType->toString());
        members.push_back({prettyName(method.name), std::move(signature), 2});
    }
    return members;
}

LspServer::DefEntry LspServer::variableEntry(const HIRVarDecl &var, const std::string &uri)
{
    const auto &position = var.namePosition.line ? var.namePosition : var.position;
    const auto name = prettyName(displayName(var.name));
    DefEntry entry{name, uri, position.line, position.col, name.size(), var.type ? prettyName(var.type->toString()) : "", "variable", memberCompletions(var.type)};
    const auto *primitive = dynamic_cast<const PrimitiveType *>(var.type.get());
    if (var.namePosition.line && !var.hasExplicitType && var.type
        && !(primitive && primitive->getPrimKind() == PrimitiveType::PrimKind::VOID))
        entry.inlayType = sourceType(*var.type);
    return entry;
}

LspServer::Index LspServer::buildIndex(const Context &context, const std::string &uri)
{
    Index index;
    if (!context.hirProgram)
        return index;

    const auto &attrs = context.stmtAttributions;
    const auto &items = context.hirProgram->items;

    auto add = [&](const std::string &name, const std::string &uri, size_t line, size_t col, size_t length, const std::string &typeStr, const std::string &kindStr)
    {
        DefEntry e;
        e.name = name;
        e.uri = uri;
        e.line = line;
        e.col = col;
        e.length = length;
        e.typeStr = typeStr;
        e.kindStr = kindStr;
        index.push_back(std::move(e));
    };

    auto walkFunction = [&](HIRFunction &f, const std::string &fileUri)
    {
        if (!f.body || fileUri != uri)
            return;
        const size_t start = f.body->position.pos;
        const size_t end = start + f.body->length;
        for (const auto &[name, type] : f.params)
            index.push_back(DefEntry{name, "", 0, 0, name.size(), type ? prettyName(type->toString()) : "", "param", memberCompletions(type), start, start, end});
        walkBlock(f.body.get(), fileUri, index);
    };

    for (size_t i = 0; i < items.size(); ++i)
    {
        std::string file = (i < attrs.size()) ? attrs[i].filePath : std::string();
        std::string fileUri = file.empty() || fs::path(file).lexically_normal() == fs::path(context.filePath).lexically_normal()
                                  ? uri
                                  : pathToUri(file);
        HIRNode *node = items[i].get();

        if (auto *f = dynamic_cast<HIRFunction *>(node))
        {
            std::string nm = prettyName(displayName(f->name));
            if (f->isMethod)
                nm = prettyName(displayName(f->associatedStruct)) + "::" + prettyName(f->name);
            add(nm, fileUri, f->position.line, f->position.col, prettyName(f->name).size(), f->type ? prettyName(f->type->toString()) : "", f->isMethod ? "method" : "function");
            walkFunction(*f, fileUri);
        }
        else if (auto *s = dynamic_cast<HIRStruct *>(node))
        {
            add(prettyName(displayName(s->name)), fileUri, s->position.line, s->position.col, prettyName(displayName(s->name)).size(), prettyName(s->name), "struct");
        }
        else if (auto *e = dynamic_cast<HIREnum *>(node))
        {
            add(prettyName(displayName(e->name)), fileUri, e->position.line, e->position.col, prettyName(displayName(e->name)).size(), prettyName(e->name), "enum");
        }
        else if (auto *t = dynamic_cast<HIRTrait *>(node))
        {
            add(prettyName(displayName(t->name)), fileUri, t->position.line, t->position.col, prettyName(displayName(t->name)).size(), prettyName(t->name), "trait");
        }
        else if (auto *v = dynamic_cast<HIRVarDecl *>(node))
        {
            if (v->isGlobal)
                index.push_back(variableEntry(*v, fileUri));
        }
        else if (auto *impl = dynamic_cast<HIRImpl *>(node))
        {
            std::string structName = prettyName(displayName(impl->structName));
            for (const auto &m : impl->methods)
            {
                add(structName + "::" + prettyName(m->name), fileUri, m->position.line, m->position.col, m->name.size(), m->type ? prettyName(m->type->toString()) : "", "method");
                walkFunction(*m, fileUri);
            }
        }
    }
    // Bare aliases are the names promoted by selective imports.
    if (auto scope = SymbolTable::getInstance().getCurrentScope())
    {
        for (const auto &[name, symbol] : scope->getSymbols())
        {
            if (isInternalName(name) || !symbol->aliasTarget)
                continue;
            const auto *target = symbol->aliasTarget;
            const char *kind = target->kind == SymbolKind::Function ? "function"
                               : target->kind == SymbolKind::Struct ? "struct"
                               : target->kind == SymbolKind::Trait  ? "trait"
                                                                    : "variable";
            index.push_back(DefEntry{name, "", 0, 0, name.size(), target->type ? prettyName(target->type->toString()) : "", kind, memberCompletions(target->type)});
        }
    }
    return index;
}

void LspServer::walkBlock(HIRBlock *block, const std::string &uri, Index &index, size_t scopeStart, size_t scopeEnd)
{
    if (!block)
        return;
    if (block->length)
    {
        scopeStart = block->position.pos;
        scopeEnd = scopeStart + block->length;
    }
    for (auto &s : block->stmts)
        walkStmt(s.get(), uri, index, scopeStart, scopeEnd);
}

void LspServer::walkStmt(HIRStmt *stmt, const std::string &uri, Index &index, size_t scopeStart, size_t scopeEnd)
{
    if (!stmt)
        return;
    if (auto *v = dynamic_cast<HIRVarDecl *>(stmt))
    {
        if (!v->isGlobal)
        {
            auto entry = variableEntry(*v, uri);
            entry.offset = v->position.pos + v->length;
            entry.scopeStart = scopeStart;
            entry.scopeEnd = scopeEnd;
            index.push_back(std::move(entry));
        }
        if (v->init && *v->init)
            walkExpr(v->init->get(), uri, index);
        if (v->elseExpr && *v->elseExpr)
            walkExpr(v->elseExpr->get(), uri, index);
    }
    else if (auto *a = dynamic_cast<HIRAssign *>(stmt))
    {
        walkExpr(a->target.get(), uri, index);
        walkExpr(a->value.get(), uri, index);
    }
    else if (auto *e = dynamic_cast<HIRExprStmt *>(stmt))
    {
        walkExpr(e->expr.get(), uri, index);
    }
    else if (auto *i = dynamic_cast<HIRIf *>(stmt))
    {
        walkExpr(i->cond.get(), uri, index);
        if (i->thenBlock)
            walkBlock(i->thenBlock.get(), uri, index, scopeStart, scopeEnd);
        if (i->elseBlock && *i->elseBlock)
            walkBlock(i->elseBlock->get(), uri, index, scopeStart, scopeEnd);
    }
    else if (auto *l = dynamic_cast<HIRLoop *>(stmt))
    {
        if (l->cond && *l->cond)
            walkExpr(l->cond->get(), uri, index);
        if (l->body)
            walkBlock(l->body.get(), uri, index, scopeStart, scopeEnd);
    }
    else if (auto *r = dynamic_cast<HIRReturn *>(stmt))
    {
        if (r->value && *r->value)
            walkExpr(r->value->get(), uri, index);
    }
    else if (auto *b = dynamic_cast<HIRBlock *>(stmt))
    {
        walkBlock(b, uri, index, scopeStart, scopeEnd);
    }
}

void LspServer::walkExpr(HIRExpr *expr, const std::string &uri, Index &index)
{
    if (!expr)
        return;
    if (auto *n = dynamic_cast<HIRNameRef *>(expr))
    {
        // A variable USE: sema has written back the resolved name and set the
        // type — index both for hover (type display).
        if (n->symbol)
            index.push_back(DefEntry{prettyName(displayName(n->name)), uri, n->position.line, n->position.col, prettyName(displayName(n->name)).size(), n->type ? prettyName(n->type->toString()) : "", "use"});
        return;
    }
    if (auto *c = dynamic_cast<HIRCall *>(expr))
    {
        if (c->callKind == HIRCall::CallKind::Method)
        {
            // Member call: index the SHORT name so `x.push_char` hovers match.
            index.push_back(DefEntry{prettyName(c->methodName), uri, c->position.line, c->position.col, c->methodName.size(), c->type ? prettyName(c->type->toString()) : "", "method"});
            if (c->object)
                walkExpr(c->object.get(), uri, index);
        }
        else if (c->callKind == HIRCall::CallKind::Static)
        {
            index.push_back(DefEntry{prettyName(displayName(c->staticTypeName)) + "::" + prettyName(c->methodName),
                uri,
                c->position.line,
                c->position.col,
                c->methodName.size(),
                "",
                "method"});
        }
        else if (c->callee)
        {
            walkExpr(c->callee.get(), uri, index);
        }
        for (auto &a : c->args)
            walkExpr(a.get(), uri, index);
        return;
    }
    if (auto *m = dynamic_cast<HIRMemberAccess *>(expr))
    {
        walkExpr(m->object.get(), uri, index);
        return;
    }
    if (auto *ix = dynamic_cast<HIRIndexAccess *>(expr))
    {
        walkExpr(ix->object.get(), uri, index);
        walkExpr(ix->index.get(), uri, index);
        return;
    }
    if (auto *b = dynamic_cast<HIRBinaryOp *>(expr))
    {
        walkExpr(b->left.get(), uri, index);
        walkExpr(b->right.get(), uri, index);
        return;
    }
    if (auto *cs = dynamic_cast<HIRCast *>(expr))
    {
        walkExpr(cs->expr.get(), uri, index);
        return;
    }
    if (auto *r = dynamic_cast<HIRRef *>(expr))
    {
        walkExpr(r->expr.get(), uri, index);
        return;
    }
    if (auto *t = dynamic_cast<HIRTry *>(expr))
    {
        // `expr?`: index the operand too (the operator itself defines no symbol).
        walkExpr(t->expr.get(), uri, index);
        return;
    }
    if (auto *s = dynamic_cast<HIRStructInit *>(expr))
    {
        for (auto &[field, val] : s->members)
            walkExpr(val.get(), uri, index);
        return;
    }
    if (auto *v = dynamic_cast<HIRVariantInit *>(expr))
    {
        for (auto &a : v->args)
            walkExpr(a.get(), uri, index);
        return;
    }
    if (auto *arr = dynamic_cast<HIRArrayLiteral *>(expr))
    {
        for (auto &e : arr->elements)
            walkExpr(e.get(), uri, index);
        return;
    }
    if (auto *match = dynamic_cast<HIRMatch *>(expr))
    {
        walkExpr(match->scrutinee.get(), uri, index);
        for (auto &arm : match->arms)
        {
            if (arm.body)
                walkBlock(arm.body.get(), uri, index);
            if (arm.tailValue)
                walkExpr(arm.tailValue.get(), uri, index);
        }
        return;
    }
}

std::string LspServer::wordAt(const std::string &text, size_t line, size_t character)
{
    const auto source = lineAt(text, line);
    size_t start = byteColumn(source, character), end = start;
    while (start > 0 && isWord(source[start - 1]))
        --start;
    while (end < source.size() && isWord(source[end]))
        ++end;
    return std::string(source.substr(start, end - start));
}

// ── queries ──────────────────────────────────────────────────────────────────

llvm::json::Value LspServer::definition(const std::string &uri, size_t line, size_t character)
{
    std::lock_guard lock(mutex_);
    auto docIt = documents_.find(uri);
    if (docIt == documents_.end())
        return llvm::json::Value(nullptr);
    std::string word = wordAt(docIt->second.text, line, character);
    if (word.empty())
        return llvm::json::Value(nullptr);
    const size_t offset = byteOffset(docIt->second.indexedText, line, character);

    // A declaration (variable/function/type/method) with a real location wins;
    // a USE falls back to the same-named variable declaration.
    for (int pass = 0; pass < 2; ++pass)
    {
        for (const auto &e : docIt->second.index)
        {
            bool isUse = e.kindStr == "use";
            bool isParam = e.kindStr == "param";
            if ((pass == 0 && (isUse || isParam)) || (pass == 1 && !isUse))
                continue;
            if (e.uri.empty())
                continue;
            if (e.name != word || !e.visibleAt(offset))
                continue;
            llvm::json::Array locs;
            llvm::json::Object loc{
                {"uri", e.uri},
                {"range", makeRange(e.line, e.col, e.length)},
            };
            locs.push_back(std::move(loc));
            return llvm::json::Value(std::move(locs));
        }
    }
    return llvm::json::Value(nullptr);
}

llvm::json::Value LspServer::hover(const std::string &uri, size_t line, size_t character)
{
    std::lock_guard lock(mutex_);
    auto docIt = documents_.find(uri);
    if (docIt == documents_.end())
        return llvm::json::Value(nullptr);
    std::string word = wordAt(docIt->second.text, line, character);
    if (word.empty())
        return llvm::json::Value(nullptr);
    const size_t offset = byteOffset(docIt->second.indexedText, line, character);
    const size_t column = byteColumn(lineAt(docIt->second.text, line), character) + 1;

    auto markdown = [](const std::string &kind, const std::string &typeStr)
    {
        std::string value = "```lis\n";
        if (!kind.empty())
            value += kind + " ";
        value += typeStr + "\n```";
        llvm::json::Object content{{"kind", "markdown"}, {"value", value}};
        return llvm::json::Value(llvm::json::Object{{"contents", std::move(content)}});
    };

    // 1. Exact declaration (variable / function / type / param).
    for (const auto &e : docIt->second.index)
    {
        if (e.kindStr == "use" || e.kindStr == "method")
            continue;
        const bool atDeclaration = e.uri == uri && e.line == line + 1 && column >= e.col && column < e.col + e.length;
        if (e.name == word && (atDeclaration || e.visibleAt(offset)) && !e.typeStr.empty())
        {
            const bool namedType = e.kindStr == "struct" || e.kindStr == "enum" || e.kindStr == "trait";
            return markdown(namedType ? e.kindStr : "", e.typeStr);
        }
    }
    // 2. A use site — show the resolved type.
    for (const auto &e : docIt->second.index)
    {
        if (e.kindStr == "use" && e.name == word && e.line == line + 1
            && column >= e.col && column < e.col + e.length && !e.typeStr.empty())
            return markdown("", e.typeStr);
    }
    // 3. Member call by short name (`push_char` → `String::push_char`).
    for (const auto &e : docIt->second.index)
    {
        if (e.kindStr != "method")
            continue;
        size_t cc = e.name.rfind("::");
        std::string shortName = (cc == std::string::npos) ? e.name : e.name.substr(cc + 2);
        if (shortName == word)
            return markdown("method " + e.name, e.typeStr);
    }
    return llvm::json::Value(nullptr);
}

llvm::json::Value LspServer::inlayHints(const std::string &uri, std::pair<size_t, size_t> start, std::pair<size_t, size_t> end)
{
    std::lock_guard lock(mutex_);
    llvm::json::Array hints;
    const auto doc = documents_.find(uri);
    if (doc == documents_.end() || doc->second.indexedRevision != doc->second.revision)
        return hints;

    // Generic instantiations can share the source declaration. Emit one hint.
    std::map<std::pair<size_t, size_t>, std::string_view> labels;
    for (const auto &entry : doc->second.index)
    {
        if (entry.uri != uri || entry.inlayType.empty() || entry.line - 1 < start.first || entry.line - 1 > end.first)
            continue;
        const size_t line = entry.line - 1;
        const size_t column = utf16Column(lineAt(doc->second.text, line), entry.col - 1 + entry.length);
        const auto position = std::pair(line, column);
        if (position >= start && position < end)
            labels.try_emplace(position, entry.inlayType);
    }
    for (const auto &[position, type] : labels)
    {
        hints.push_back(llvm::json::Object{
            {"position", llvm::json::Object{{"line", position.first}, {"character", position.second}}},
            {"label", ": " + std::string(type)},
            {"kind", 1}, // Type
        });
    }
    return hints;
}

llvm::json::Value LspServer::completion(const std::string &uri, size_t line, size_t character)
{
    static const std::vector<std::pair<std::string, int>> keywords = {
        {"impt", 14},
        {"struct", 22},
        {"enum", 13},
        {"trait", 11},
        {"impl", 11},
        {"fn", 3},
        {"extern", 14},
        {"export", 14},
        {"let", 13},
        {"mut", 14},
        {"pub", 14},
        {"ret", 14},
        {"if", 14},
        {"else", 14},
        {"while", 14},
        {"for", 14},
        {"in", 14},
        {"match", 14},
        {"break", 14},
        {"continue", 14},
        {"as", 14},
        {"self", 6},
        {"move", 14},
        {"true", 16},
        {"false", 16},
        {"i8", 7},
        {"i16", 7},
        {"i32", 7},
        {"i64", 7},
        {"f32", 7},
        {"f64", 7},
        {"bool", 17},
        {"char", 7},
        {"CStr", 7},
        {"void", 7},
        {"never", 7},
    };

    std::lock_guard lock(mutex_);
    const auto doc = documents_.find(uri);
    llvm::json::Array items;
    if (doc == documents_.end())
        return items;

    const auto &document = doc->second;
    const auto source = lineAt(document.text, line);
    const size_t cursor = byteColumn(source, character);
    const size_t offset = byteOffset(document.indexedText, line, character);
    size_t prefixStart = cursor;
    while (prefixStart > 0 && isWord(source[prefixStart - 1]))
        --prefixStart;
    const auto prefix = source.substr(prefixStart, cursor - prefixStart);

    std::set<std::string> seen;
    auto emit = [&](const std::string &label, int kind, const std::string &detail = "")
    {
        if (!label.starts_with(prefix) || !seen.insert(label).second)
            return;
        llvm::json::Object item{{"label", label}, {"kind", kind}};
        if (!detail.empty())
            item["detail"] = detail;
        items.push_back(std::move(item));
    };

    if (prefixStart > 0 && source[prefixStart - 1] == '.')
    {
        const size_t receiverEnd = prefixStart - 1;
        size_t receiverStart = receiverEnd;
        while (receiverStart > 0 && isWord(source[receiverStart - 1]))
            --receiverStart;
        if (receiverStart == receiverEnd || (receiverStart > 0 && source[receiverStart - 1] == '.'))
            return items;
        const auto receiver = source.substr(receiverStart, receiverEnd - receiverStart);
        for (const auto &entry : document.index)
        {
            if (entry.name != receiver || !entry.visibleAt(offset) || entry.members.empty())
                continue;
            for (const auto &member : entry.members)
                emit(member.name, member.kind, member.detail);
            return items;
        }
        return items;
    }

    // Offer names usable without a qualifier, with local names first.
    for (const auto &entry : document.index)
        if (entry.scopeEnd != 0 && entry.visibleAt(offset))
            emit(entry.name, 6, entry.typeStr);
    for (const auto &entry : document.index)
    {
        if ((!entry.uri.empty() && entry.uri != uri) || entry.scopeEnd != 0
            || entry.kindStr == "use" || entry.kindStr == "method")
            continue;
        int kind = entry.kindStr == "function" ? 3 : entry.kindStr == "struct" ? 22
                                                 : entry.kindStr == "enum"     ? 13
                                                 : entry.kindStr == "trait"    ? 11
                                                                               : 6;
        emit(entry.name, kind, entry.typeStr);
    }
    for (const auto &[kw, kind] : keywords)
        emit(kw, kind);
    return items;
}
