/**
 * Copyright 2026, LiserverYang. All rights reserved.
 * MIT License.
 *
 * LspServer — open documents, compiler diagnostics, and symbol queries.
 */

#pragma once

#include "Core/Context.hpp"

#include "llvm/Support/JSON.h"

#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

class LspServer
{
public:
    LspServer(std::string stdLibDir, std::function<void(llvm::json::Object)> publish);
    ~LspServer();
    void shutdown();

    /// file:// URI ↔ filesystem path (Windows drive letters handled).
    static std::string uriToPath(const std::string &uri);
    static std::string pathToUri(const std::string &path);

    // ── document sync ─────────────────────────────────────────────────────
    void openDocument(const std::string &uri, std::string text, std::optional<int64_t> version);
    void changeDocument(const std::string &uri, std::string text, std::optional<int64_t> version);
    void closeDocument(const std::string &uri);

    // ── symbol queries (0-based line/character) ────────────────────────────
    llvm::json::Value definition(const std::string &uri, size_t line, size_t character);
    llvm::json::Value hover(const std::string &uri, size_t line, size_t character);
    llvm::json::Value completion(const std::string &uri, size_t line, size_t character);
    llvm::json::Value inlayHints(const std::string &uri, std::pair<size_t, size_t> start, std::pair<size_t, size_t> end);

private:
    struct Member
    {
        std::string name, detail;
        int kind;
    };

    /// One indexable symbol (rebuilt after every compile).
    struct DefEntry
    {
        std::string name; // pretty (module prefix stripped) name
        std::string uri;  // symbol's file
        size_t line, col; // 1-based, from HIR position
        size_t length;
        std::string typeStr; // pretty type, for hover
        std::string kindStr; // "function"/"struct"/"enum"/"trait"/"variable"/"method"/"use"
        std::vector<Member> members;
        size_t offset = 0;
        size_t scopeStart = 0;
        size_t scopeEnd = 0; // zero for items outside a local lexical scope
        std::string inlayType;
        bool visibleAt(size_t at) const
        {
            return scopeEnd == 0 || (scopeStart <= at && at < scopeEnd && offset <= at);
        }
    };

    using Index = std::vector<DefEntry>;
    struct Document
    {
        std::string text;
        std::string indexedText;
        Index index;
        std::optional<int64_t> version;
        size_t revision = 0;
        size_t indexedRevision = 0;
        bool pending = false;
    };

    void analyzeDocuments();
    void analyze(const std::string &uri, const std::string &text, size_t revision);
    bool isCurrent(const std::string &uri, size_t revision);

    static Index buildIndex(const Context &context, const std::string &uri);
    static DefEntry variableEntry(const HIRVarDecl &var, const std::string &uri);
    static std::vector<Member> memberCompletions(std::shared_ptr<Type> type);
    /// Recursively walk a statement block collecting vars/uses/methods.
    static void walkBlock(HIRBlock *block, const std::string &uri, Index &index, size_t scopeStart = 0, size_t scopeEnd = 0);
    static void walkStmt(HIRStmt *stmt, const std::string &uri, Index &index, size_t scopeStart, size_t scopeEnd);
    static void walkExpr(HIRExpr *expr, const std::string &uri, Index &index);
    /// The word at (line, character) in `text` (identifier chars).
    static std::string wordAt(const std::string &text, size_t line, size_t character);
    static llvm::json::Object makeRange(size_t line, size_t col, size_t length);
    /// Strip module prefixes ("math$max" → "max") from every token in `s`.
    static std::string prettyName(const std::string &s);

    std::string stdLibDir_;
    std::function<void(llvm::json::Object)> publish_;
    std::mutex mutex_;
    std::condition_variable pendingWork_;
    std::map<std::string, Document> documents_;
    size_t nextRevision_ = 0;
    bool stopping_ = false;
    // Only this thread runs compiler passes, which share Logger and SymbolTable.
    std::thread worker_;
};
