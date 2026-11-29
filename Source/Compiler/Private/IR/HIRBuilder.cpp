/**
 * Copyright 2026, LiserverYang. All rights reserved.
 * MIT License.
 */

#include "IR/HIRBuilder.hpp"
#include "Core/NumericLiteral.hpp"
#include "Logger/Logger.hpp"

// Helper: convert an AST TypeNode pointer into an HIRRawType.
static HIRRawType toRaw(const TypeNode *n)
{
    if (!n) return {};
    HIRRawType r;
    r.name = n->typeName;
    r.isRef = n->isReference;
    r.isMutRef = n->isMutReference;
    r.isPresent = true;
    r.isPrimitive = (n->kind == TypeNode::TypeKind::Primitive);
    // Recursively preserve generic args (e.g. Option<i32>), otherwise a typed
    // reference like `Option<i32>` silently degrades to the un-instantiated `Option`.
    for (auto &ga : n->genericArgs)
        r.genericArgs.push_back(toRaw(ga.get()));
    // Array type `[T; N]` (r.element is a shared_ptr to a nested raw type).
    if (n->isArray)
    {
        r.isArray = true;
        r.element = std::make_shared<HIRRawType>(toRaw(n->elementType.get()));
        r.arraySize = n->arraySize;
    }
    // Pointer type `*T` / `*mut T` (r.element is the pointee).
    if (n->isPointer)
    {
        r.isPtr = true;
        r.isMutPtr = n->isMutPointer;
        r.element = std::make_shared<HIRRawType>(toRaw(n->pointee.get()));
    }
    // Function type `fn(A, B) -> R` (r.paramTypes + r.element = return type).
    if (n->kind == TypeNode::TypeKind::Function)
    {
        r.isFunction = true;
        for (auto &p : n->paramTypes)
            r.paramTypes.push_back(toRaw(p.get()));
        r.element = std::make_shared<HIRRawType>(toRaw(n->returnType.get()));
    }
    return r;
}

// Convert AST GenericConstraints (with TypeNode args) to HIRGenericConstraints.
static std::vector<HIRGenericConstraint> toHIRConstraints(const std::vector<GenericConstraint> &cs)
{
    std::vector<HIRGenericConstraint> out;
    for (const auto &c : cs)
    {
        HIRGenericConstraint hc;
        hc.traitName = c.name;
        for (const auto &arg : c.args)
            hc.args.push_back(toRaw(arg.get()));
        out.push_back(std::move(hc));
    }
    return out;
}

// ---------------------------------------------------------------------------
std::string HIRBuilder::resolveModuleRef(const std::string &name) const
{
    // A `$`-prefixed name is already internal (baked by the Parser for `m::X`).
    // A bare name refers to the current module's own namespace. Selective-import
    // promotion happens at the PARSER level (it registers promoted enum/type
    // names in knownEnums/knownTypes under the importing module's internal
    // name, so dispatch here sees the promoted name directly).
    return isInternalName(name) ? name : internalName(currentModule_, name);
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(Program *node)
{
    if (!node) return;

    context->hirProgram = std::make_unique<HIRProgram>();
    context->hirProgram->position = node->position;
    context->hirProgram->length = node->length;

    // Walk globalStatements in parallel with Context::stmtAttributions (filled
    // by the Parser, one entry per statement) so each top-level declaration
    // knows which module it belongs to and gets the module prefix.
    for (size_t i = 0; i < node->globalStatements.size(); ++i)
    {
        auto &it = node->globalStatements[i];
        std::string savedModule = currentModule_;
        if (i < context->stmtAttributions.size())
            currentModule_ = context->stmtAttributions[i].modulePath;

        it->accept(this);
        currentModule_ = savedModule;

        context->hirProgram->items.emplace_back((HIRNode *)nodeStack.top().release());
        nodeStack.pop();
    }
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(ImportStmt *node)
{
    auto result = std::make_unique<HIRImport>();
    result->position = node->position;
    result->length = node->length;
    if (node->modulePath)
    {
        for (auto &seg : node->modulePath->pathSegments)
            result->path.push_back(seg);
    }
    result->symbols = node->symbols;
    result->alias = node->alias;
    nodeStack.push(std::move(result));
}

void HIRBuilder::visit(TypeNode *node) {} // nothing to push — callers use toRaw()

void HIRBuilder::visit(MemberVarDef *node) {}

void HIRBuilder::visit(Param *node) {} // handled inline by parent visitors

void HIRBuilder::visit(SelfParam *node) {} // handled inline

// ---------------------------------------------------------------------------
void HIRBuilder::visit(StructDef *node)
{
    auto result = std::make_unique<HIRStruct>();
    result->name = internalName(currentModule_, node->name);
    result->position = node->position;
    result->length = node->length;
    result->isReprC = node->isReprC;
    result->isPacked = node->isPacked;
    result->isVolatile = node->isVolatile;

    if (!node->genericParams.empty())
    {
        result->isGeneric = true;

        for (auto &gParam : node->genericParams)
        {
            result->gParams.push_back(std::make_shared<GenericParamType>(gParam->name));
            result->unsolveConstraints[gParam->name] = toHIRConstraints(gParam->constraints);
        }
    }

    for (auto &m : node->members)
    {
        HIRStruct::Member member;
        member.name = m->name;
        member.isPublic = m->isPublic;
        member.rawType = toRaw(m->type.get());
        result->members.push_back(std::move(member));
    }

    nodeStack.push(std::move(result));
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(EnumDef *node)
{
    auto result = std::make_unique<HIREnum>();
    result->name = internalName(currentModule_, node->name);
    result->position = node->position;
    result->length = node->length;

    if (!node->genericParams.empty())
    {
        result->isGeneric = true;

        for (auto &gParam : node->genericParams)
        {
            result->gParams.push_back(std::make_shared<GenericParamType>(gParam->name));
            result->unsolveConstraints[gParam->name] = toHIRConstraints(gParam->constraints);
        }
    }

    for (auto &v : node->variants)
    {
        HIREnum::Variant variant;
        variant.name = v->name;
        for (auto &pt : v->payloadTypes)
            variant.payloadRawTypes.push_back(toRaw(pt.get()));
        result->variants.push_back(std::move(variant));
    }

    nodeStack.push(std::move(result));
}

// Variants are built directly in visit(EnumDef); standalone visits are no-ops.
void HIRBuilder::visit(EnumVariant *node)
{
    (void)node;
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(TraitDef *node)
{
    auto result = std::make_unique<HIRTrait>();
    result->name = internalName(currentModule_, node->name);
    result->position = node->position;
    result->length = node->length;

    if (!node->genericParams.empty())
    {
        result->isGeneric = true;

        for (auto &gParam : node->genericParams)
        {
            result->gParams.push_back(std::make_shared<GenericParamType>(gParam->name));
            result->unsolveConstraints[gParam->name] = toHIRConstraints(gParam->constraints);
        }
    }

    for (auto &method : node->methods)
    {
        method->accept(this);
        result->methods.emplace_back(
            std::unique_ptr<HIRFunction>(dynamic_cast<HIRFunction *>(nodeStack.top().release())));
        nodeStack.pop();
    }

    nodeStack.push(std::move(result));
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(MemberFunctionDef *node)
{
    auto result = std::make_unique<HIRFunction>();
    result->position = node->position;
    result->length = node->length;
    result->name = node->name; // method name stays bare: `math$Option::new`
    result->isMethod = true;
    result->associatedStruct = node->structName.empty() ? "" : internalName(currentModule_, node->structName);
    result->associatedTrait = node->traitName.empty() ? "" : internalName(currentModule_, node->traitName);

    // Self param
    if (node->selfParam.has_value())
    {
        result->hasSelf = true;
        result->selfIsRef = node->selfParam.value()->isRef;
        result->selfIsMut = node->selfParam.value()->isMut;
    }
    else
    {
        result->isStatic = true;
    }

    // Return type
    if (node->returnType.has_value())
    {
        result->hasReturnType = true;
        result->rawReturnType = toRaw(node->returnType.value().get());
    }

    if (!node->genericParams.empty())
    {
        result->isGeneric = true;

        for (auto &gParam : node->genericParams)
        {
            result->gParams.push_back(std::make_shared<GenericParamType>(gParam->name));
            result->unsolveConstraints[gParam->name] = toHIRConstraints(gParam->constraints);
        }
    }

    // Params
    for (auto &param : node->params)
    {
        HIRRawType rt;
        if (param->type.has_value())
            rt = toRaw(param->type.value().get());
        result->rawParams.emplace_back(param->name, rt);
    }

    // Body
    if (node->body.has_value())
    {
        node->body.value()->accept(this);
        result->body.reset(dynamic_cast<HIRBlock *>(nodeStack.top().release()));
        nodeStack.pop();
    }

    nodeStack.push(std::move(result));
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(StructImpl *node)
{
    auto result = std::make_unique<HIRImpl>();
    result->position = node->position;
    result->length = node->length;
    result->structName = node->structName.empty() ? "" : internalName(currentModule_, node->structName);
    if (node->traitName.has_value() && !node->traitName->empty())
        result->traitName = internalName(currentModule_, *node->traitName);

    if (!node->genericParams.empty())
    {
        for (auto &gParam : node->genericParams)
        {
            result->gParams.push_back(std::make_shared<GenericParamType>(gParam->name));
            result->unsolveConstraints[gParam->name] = toHIRConstraints(gParam->constraints);
        }
    }

    for (auto &arg : node->traitGenericArgs)
    {
        result->traitGenericArgs.push_back(toRaw(arg.get()));
    }

    for (auto &arg : node->structGenericArgs)
    {
        result->structGenericArgs.push_back(toRaw(arg.get()));
    }

    for (auto &method : node->methods)
    {
        method->accept(this);
        result->methods.emplace_back(
            std::unique_ptr<HIRFunction>(dynamic_cast<HIRFunction *>(nodeStack.top().release())));
        nodeStack.pop();
    }

    nodeStack.push(std::move(result));
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(FunctionDef *node)
{
    auto result = std::make_unique<HIRFunction>();
    result->position = node->position;
    result->length = node->length;
    // An `extern "C"` declaration keeps its BARE name: it names a C symbol, not a
    // Lis definition, so it must not be module-prefixed (codegen emits a call to
    // exactly this name) and every module that declares it shares one symbol.
    result->isExtern = node->isExtern;
    result->isExport = node->isExport;
    result->cName = node->cName;
    result->isVariadic = node->isVariadic;
    // Both FFI directions keep their DECLARATION name visible and BARE (no module
    // prefix): an extern binds a C symbol shared by every module, and an export IS
    // the symbol C looks up. The emitted name travels separately in `cName` (they
    // differ under #[link_name]).
    result->name = (node->isExtern || node->isExport)
                       ? node->name
                       : internalName(currentModule_, node->name);
    result->isMethod = false;
    result->isStatic = true;
    result->isTraitMethod = false;

    if (node->returnType.has_value())
    {
        result->hasReturnType = true;
        result->rawReturnType = toRaw(node->returnType.value().get());
    }

    if (!node->genericParams.empty())
    {
        result->isGeneric = true;

        for (auto &gParam : node->genericParams)
        {
            result->gParams.push_back(std::make_shared<GenericParamType>(gParam->name));
            result->unsolveConstraints[gParam->name] = toHIRConstraints(gParam->constraints);
        }
    }

    for (auto &param : node->params)
    {
        HIRRawType rt;
        if (param->type.has_value())
            rt = toRaw(param->type.value().get());
        result->rawParams.emplace_back(param->name, rt);
    }

    if (node->body)
    {
        node->body->accept(this);
        result->body.reset(dynamic_cast<HIRBlock *>(nodeStack.top().release()));
        nodeStack.pop();
    }

    nodeStack.push(std::move(result));
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(GlobalVarDef *node)
{
    auto result = std::make_unique<HIRVarDecl>();
    result->position = node->position;
    result->length = node->length;
    result->name = internalName(currentModule_, node->name);
    result->namePosition = node->namePosition;
    result->isGlobal = true;
    // Globals are mutable (the grammar has no `mut` keyword for them, but
    // assignment to a global is the only shared-mutable-state mechanism).
    result->isMutable = true;
    // `#[volatile(<addr>)]` / `#[volatile(sym = <name>)]`: where this global lives.
    result->volatileAddr = node->volatileAddr;
    result->volatileSym = node->volatileSym;

    if (node->type.has_value())
    {
        result->hasExplicitType = true;
        result->rawType = toRaw(node->type.value().get());
    }

    if (node->initValue)
    {
        node->initValue->accept(this);
        result->init = std::unique_ptr<HIRExpr>((HIRExpr *)nodeStack.top().release());
        nodeStack.pop();
    }

    nodeStack.push(std::move(result));
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(CompoundStmt *node)
{
    auto result = std::make_unique<HIRBlock>();
    result->position = node->position;
    result->length = node->length;

    for (auto &stmt : node->statements)
    {
        stmt->accept(this);
        result->stmts.emplace_back((HIRStmt *)nodeStack.top().release());
        nodeStack.pop();
    }

    nodeStack.push(std::move(result));
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(IfStmt *node)
{
    auto result = std::make_unique<HIRIf>();
    result->position = node->position;
    result->length = node->length;

    node->condition->accept(this);
    result->cond.reset(dynamic_cast<HIRExpr *>(nodeStack.top().release()));
    nodeStack.pop();

    // A branch may be a BARE statement rather than a block: `if a if b {...}`
    // (then is an IfStmt) and `else if ...` (else is an IfStmt) both reach here
    // with a non-HIRBlock on the stack. The old code did a blind
    // dynamic_cast<HIRBlock*>, producing a null block, and MIRBuilder's
    // buildBlock(nullptr) SEGFAULTED on the else-if chain. Wrap any non-block
    // branch in a synthetic block (a bare-if branch IS "a block containing that
    // one statement"), so thenBlock/elseBlock are always real blocks.
    auto asBranchBlock = [&](Stmt *branchNode) -> std::unique_ptr<HIRBlock>
    {
        HIRNode *top = nodeStack.top().release();
        nodeStack.pop();
        if (auto *blk = dynamic_cast<HIRBlock *>(top))
            return std::unique_ptr<HIRBlock>(blk);
        auto blk = std::make_unique<HIRBlock>();
        blk->position = branchNode->position;
        blk->length = branchNode->length;
        blk->stmts.emplace_back(static_cast<HIRStmt *>(top));
        return blk;
    };

    node->thenBranch->accept(this);
    result->thenBlock = asBranchBlock(node->thenBranch.get());

    if (node->elseBranch.has_value())
    {
        node->elseBranch.value()->accept(this);
        result->elseBlock = asBranchBlock(node->elseBranch.value().get());
    }

    nodeStack.push(std::move(result));
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(MatchExpr *node)
{
    auto result = std::make_unique<HIRMatch>();
    result->position = node->position;
    result->length = node->length;

    node->scrutinee->accept(this);
    result->scrutinee.reset(dynamic_cast<HIRExpr *>(nodeStack.top().release()));
    nodeStack.pop();

    for (auto &arm : node->arms)
    {
        HIRMatch::Arm ha;
        ha.variantName = arm->pattern->variantName;
        ha.isWildcard = arm->pattern->isWildcard;
        for (auto &binding : arm->pattern->bindings)
            ha.bindings.emplace_back(binding, nullptr);

        if (arm->body)
        {
            arm->body->accept(this);
            ha.body.reset(dynamic_cast<HIRBlock *>(nodeStack.top().release()));
            nodeStack.pop();
        }
        else if (arm->tailValue)
        {
            arm->tailValue->accept(this);
            ha.tailValue.reset(dynamic_cast<HIRExpr *>(nodeStack.top().release()));
            nodeStack.pop();
        }

        result->arms.push_back(std::move(ha));
    }

    nodeStack.push(std::move(result));
}

// Patterns/arms are built directly in visit(MatchExpr); standalone visits are
// no-ops.
void HIRBuilder::visit(Pattern *node)
{
    (void)node;
}
void HIRBuilder::visit(MatchArm *node)
{
    (void)node;
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(BreakStmt *node)
{
    auto result = std::make_unique<HIRBreak>();
    result->position = node->position;
    result->length = node->length;
    nodeStack.push(std::move(result));
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(ContinueStmt *node)
{
    auto result = std::make_unique<HIRContinue>();
    result->position = node->position;
    result->length = node->length;
    nodeStack.push(std::move(result));
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(ReturnStmt *node)
{
    auto result = std::make_unique<HIRReturn>();
    result->position = node->position;
    result->length = node->length;

    if (node->returnValue.has_value())
    {
        node->returnValue.value()->accept(this);
        result->value = std::unique_ptr<HIRExpr>((HIRExpr *)nodeStack.top().release());
        nodeStack.pop();
    }

    nodeStack.push(std::move(result));
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(DeclStmt *node)
{
    auto result = std::make_unique<HIRVarDecl>();
    result->position = node->position;
    result->length = node->length;
    result->name = node->name;
    result->namePosition = node->namePosition;
    result->isMutable = node->isMutable;
    result->isGlobal = false;

    if (node->type.has_value())
    {
        result->hasExplicitType = true;
        result->rawType = toRaw(node->type.value().get());
    }

    if (node->initValue.has_value())
    {
        node->initValue.value()->accept(this);
        result->init = std::unique_ptr<HIRExpr>((HIRExpr *)nodeStack.top().release());
        nodeStack.pop();
    }

    if (node->elseValue.has_value())
    {
        node->elseValue.value()->accept(this);
        result->elseExpr = std::unique_ptr<HIRExpr>((HIRExpr *)nodeStack.top().release());
        nodeStack.pop();
    }

    nodeStack.push(std::move(result));
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(AssignStmt *node)
{
    auto result = std::make_unique<HIRAssign>();
    result->position = node->position;
    result->length = node->length;

    if (!node->compoundOp.empty())
    {
        result->isCompound = true;
        if (node->compoundOp == "+=")
            result->compoundOp = HIRBinaryOp::OpKind::Add;
        else if (node->compoundOp == "-=")
            result->compoundOp = HIRBinaryOp::OpKind::Sub;
        else if (node->compoundOp == "*=")
            result->compoundOp = HIRBinaryOp::OpKind::Mul;
        else if (node->compoundOp == "/=")
            result->compoundOp = HIRBinaryOp::OpKind::Div;
        else if (node->compoundOp == "%=")
            result->compoundOp = HIRBinaryOp::OpKind::Mod;
        else
            throw std::runtime_error("HIRBuilder: unknown compound assignment '" + node->compoundOp + "'");
    }

    node->target->accept(this);
    result->target.reset(dynamic_cast<HIRExpr *>(nodeStack.top().release()));
    nodeStack.pop();

    node->value->accept(this);
    result->value.reset(dynamic_cast<HIRExpr *>(nodeStack.top().release()));
    nodeStack.pop();

    nodeStack.push(std::move(result));
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(ExprStmt *node)
{
    auto result = std::make_unique<HIRExprStmt>();
    result->position = node->position;
    result->length = node->length;

    if (node->expression)
    {
        node->expression->accept(this);
        result->expr.reset(dynamic_cast<HIRExpr *>(nodeStack.top().release()));
        nodeStack.pop();
    }

    nodeStack.push(std::move(result));
}

// ---------------------------------------------------------------------------
// Desugar `for x in iterable { body }` into existing HIR constructs. The fetch
// happens at the TOP of the loop so that `continue` (which jumps to the loop
// header) re-fetches the next element instead of looping on a stale value:
//     {
//         let mut __it = iterable;
//         while true {
//             let __opt = __it.next();
//             if __opt.is_some {
//                 let x = __opt.value;
//                 <body>
//             } else {
//                 break;
//             }
//         }
//     }
// The iterator protocol (next() -> Option<T>) lives in the stdlib. The internal
// `break` is the same HIRBreak node user code produces.
// ---------------------------------------------------------------------------

void HIRBuilder::visit(ForStmt *node)
{
    auto position = node->position;
    auto length = node->length;

    // Unique per-loop temporaries so nested for-loops don't collide through
    // the MIRBuilder's flat varMap_ (which is not scope-aware on block exit).
    std::string itName = "__it_" + std::to_string(forLoopCtr_);
    std::string optName = "__opt_" + std::to_string(forLoopCtr_);
    // Only the borrowing form needs a source reference (see below).
    std::string srcName = "__src_" + std::to_string(forLoopCtr_);
    forLoopCtr_++;

    // Which form?
    //   * "for x in move e"        -> consume e (the historical desugaring).
    //   * "for x in e" with e a PLACE (a name, a field, an index, a deref)
    //                              -> borrow e for the loop and yield &T.
    //   * "for x in e" with e an RVALUE (range(1, 5), Countdown::new(3), a call
    //     result)                  -> consume it: a temporary dies with the let
    //     that would hold the reference, so it cannot be borrowed at all.
    auto isPlaceExpr = [](Expr *e) -> bool
    {
        return dynamic_cast<IdentifierExpr *>(e) != nullptr
               || dynamic_cast<MemberAccess *>(e) != nullptr
               || dynamic_cast<IndexAccess *>(e) != nullptr
               || dynamic_cast<DerefExpr *>(e) != nullptr;
    };
    const bool byBorrow = !node->isMove && isPlaceExpr(node->iterable.get());

    auto nameRef = [&](const std::string &name)
    {
        auto n = std::make_unique<HIRNameRef>();
        n->position = position;
        n->length = length;
        n->name = name;
        return n;
    };

    auto callNext = [&](const std::string &receiverName)
    {
        auto c = std::make_unique<HIRCall>();
        c->position = position;
        c->length = length;
        c->callKind = HIRCall::CallKind::Method;
        c->object = nameRef(receiverName);
        c->methodName = "next";
        return c;
    };

    auto memberOf = [&](const std::string &objName, const std::string &field)
    {
        auto m = std::make_unique<HIRMemberAccess>();
        m->position = position;
        m->length = length;
        m->object = nameRef(objName);
        m->memberName = field;
        return m;
    };

    // The iterable expression, evaluated once into the iterator local.
    node->iterable->accept(this);
    auto iterExpr = std::unique_ptr<HIRExpr>((HIRExpr *)nodeStack.top().release());
    nodeStack.pop();

    // User body as a flat list of statements.
    node->body->accept(this);
    auto bodyStmt = std::unique_ptr<HIRStmt>((HIRStmt *)nodeStack.top().release());
    nodeStack.pop();

    std::vector<std::unique_ptr<HIRStmt>> bodyStmts;
    if (auto *blk = dynamic_cast<HIRBlock *>(bodyStmt.get()))
        bodyStmts = std::move(blk->stmts);
    else
        bodyStmts.push_back(std::move(bodyStmt));

    // let [__src = &<place>;] let mut __it = <iterable | __src.iter()>;
    std::unique_ptr<HIRVarDecl> srcDecl;
    if (byBorrow)
    {
        // The promoted reference is what makes the borrow TRACKED: "let __src = &v"
        // promotes it (visit(HIRVarDecl)), so writing or moving v inside the body
        // is E4001 instead of silent corruption, and the borrow ends with the
        // block — the collection is usable again after the loop.
        auto ref = std::make_unique<HIRRef>();
        ref->position = position;
        ref->length = length;
        ref->isMutable = false;
        ref->expr = std::move(iterExpr);

        srcDecl = std::make_unique<HIRVarDecl>();
        srcDecl->position = position;
        srcDecl->length = length;
        srcDecl->name = srcName;
        srcDecl->isMutable = false;
        srcDecl->isGlobal = false;
        srcDecl->init = std::move(ref);

        auto iterCall = std::make_unique<HIRCall>();
        iterCall->position = position;
        iterCall->length = length;
        iterCall->callKind = HIRCall::CallKind::Method;
        iterCall->object = nameRef(srcName);
        iterCall->methodName = "iter";
        iterExpr = std::move(iterCall);
    }

    auto itDecl = std::make_unique<HIRVarDecl>();
    itDecl->position = position;
    itDecl->length = length;
    itDecl->name = itName;
    itDecl->isMutable = true;
    itDecl->isGlobal = false;
    itDecl->init = std::move(iterExpr);

    // while true {
    //     let __opt = __it.next();            // fetch at the TOP — continue lands here
    //     if __opt.is_some {
    //         let <loopVar> = __opt.value;
    //         <user body>                     // user break → exit, continue → refetch
    //     } else {
    //         break;                          // internal break on exhaustion
    //     }
    // }
    auto loop = std::make_unique<HIRLoop>();
    loop->position = position;
    loop->length = length;

    auto trueLit = std::make_unique<HIRLiteral>();
    trueLit->position = position;
    trueLit->length = length;
    trueLit->kind = HIRLiteral::Kind::Bool;
    trueLit->value = true;
    loop->cond = std::move(trueLit);

    auto loopBody = std::make_unique<HIRBlock>();
    loopBody->position = position;
    loopBody->length = length;

    // let __opt = __it.next();
    auto optDecl = std::make_unique<HIRVarDecl>();
    optDecl->position = position;
    optDecl->length = length;
    optDecl->name = optName;
    optDecl->isMutable = false;
    optDecl->isGlobal = false;
    optDecl->init = callNext(itName);
    loopBody->stmts.push_back(std::move(optDecl));

    // match __opt { some(<loopVar>) => { body }, _ => { break } }
    auto matchExpr = std::make_unique<HIRMatch>();
    matchExpr->position = position;
    matchExpr->length = length;
    matchExpr->scrutinee = nameRef(optName);

    HIRMatch::Arm someArm;
    someArm.variantName = "Some";
    someArm.bindings.emplace_back(node->loopVar, nullptr);
    auto someBlock = std::make_unique<HIRBlock>();
    someBlock->position = position;
    someBlock->length = length;
    for (auto &s : bodyStmts)
        someBlock->stmts.push_back(std::move(s));
    someArm.body = std::move(someBlock);

    HIRMatch::Arm wildArm;
    wildArm.isWildcard = true;
    auto wildBlock = std::make_unique<HIRBlock>();
    wildBlock->position = position;
    wildBlock->length = length;
    auto brk = std::make_unique<HIRBreak>();
    brk->position = position;
    brk->length = length;
    wildBlock->stmts.push_back(std::move(brk));
    wildArm.body = std::move(wildBlock);

    matchExpr->arms.push_back(std::move(someArm));
    matchExpr->arms.push_back(std::move(wildArm));

    auto matchStmt = std::make_unique<HIRExprStmt>();
    matchStmt->position = position;
    matchStmt->length = length;
    matchStmt->expr = std::move(matchExpr);
    loopBody->stmts.push_back(std::move(matchStmt));

    loop->body = std::move(loopBody);

    // { let __src; let mut __it; while ... }
    auto outer = std::make_unique<HIRBlock>();
    outer->position = position;
    outer->length = length;
    if (srcDecl)
        outer->stmts.push_back(std::move(srcDecl));
    outer->stmts.push_back(std::move(itDecl));
    outer->stmts.push_back(std::move(loop));

    // NOTE: a `let __hold = &*__src;` PIN used to follow the loop to
    // keep the source borrow alive across the body — the tree-based checker ended
    // a borrow at its holder's last use, and the iterator is built from __src
    // BEFORE the loop, so `for x in v { v.push(1); }` would have slipped through
    // and corrupted the loop (a push can reallocate the buffer under the
    // iterator). The MIR checker instead CARRIES the borrow into the iterator
    // value: `__it = call iter(__src)` returns a VecIter whose `src` field points
    // at the same Vec, and carriesReferenceTo() moves the borrow's holder onto
    // __it — so the borrow is live exactly as long as the iterator is. The pin
    // became redundant and was removed; the soundness case is covered by
    // RuntimeTest.ForBorrowBodyCannotMutateTheSource and the legal one by
    // ForBorrowsAPlaceAndKeepsItUsable (which pushes AFTER the loop).

    nodeStack.push(std::move(outer));
}

void HIRBuilder::visit(WhileStmt *node)
{
    auto result = std::make_unique<HIRLoop>();
    result->position = node->position;
    result->length = node->length;

    node->condition->accept(this);
    result->cond = std::unique_ptr<HIRExpr>((HIRExpr *)nodeStack.top().release());
    nodeStack.pop();

    node->body->accept(this);
    result->body.reset(dynamic_cast<HIRBlock *>(nodeStack.top().release()));
    nodeStack.pop();

    nodeStack.push(std::move(result));
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(LiteralExpr *node)
{
    auto result = std::make_unique<HIRLiteral>();
    result->position = node->position;
    result->length = node->length;

    switch (node->kind)
    {
    case LiteralExpr::LiteralType::Int:
        result->kind = HIRLiteral::Kind::Int;
        // Guard against integer literals too large for int64 (`std::stoll`
        // throws std::out_of_range → std::terminate). The Lexer accepts any
        // digit run — only conversion reveals the overflow. Catch it, fall back
        // to 0 so the AST stays well-formed, and flag the literal; the semantic
        // analyzer reports the overflow (the builder cannot log it: sema's
        // run() resets the error count before visiting, so a builder error
        // would be silently discarded and the literal would silently become 0).
        try
        {
            result->value = parseIntegerLiteral(node->value);
        }
        catch (const std::exception &)
        {
            result->value = int64_t{0};
            result->overflowed = true;
        }
        break;
    case LiteralExpr::LiteralType::Float:
        result->kind = HIRLiteral::Kind::Float;
        // Same guard for floats: `1e+` (if it ever reaches here) and other
        // malformed forms throw std::invalid_argument. `std::stod` on a huge
        // exponent returns inf rather than throwing, which is acceptable C
        // behaviour (IEEE-754 overflow), so only the exception path is handled.
        try
        {
            result->value = parseFloatLiteral(node->value);
        }
        catch (const std::exception &)
        {
            result->value = 0.0;
            result->overflowed = true;
        }
        break;
    case LiteralExpr::LiteralType::String:
        result->kind = HIRLiteral::Kind::String;
        result->value = node->value;
        break;
    case LiteralExpr::LiteralType::Bool:
        result->kind = HIRLiteral::Kind::Bool;
        result->value = (node->value == "true");
        break;
    case LiteralExpr::LiteralType::Char:
        result->kind = HIRLiteral::Kind::Char;
        result->value = node->value.empty() ? '\0' : node->value[0];
        break;
    }

    nodeStack.push(std::move(result));
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(IdentifierExpr *node)
{
    auto result = std::make_unique<HIRNameRef>();
    result->position = node->position;
    result->length = node->length;
    result->name = node->name;
    // symbol / scope / type left null — filled by HIRSemanticAnalyzer
    nodeStack.push(std::move(result));
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(StructInitExpr *node)
{
    auto result = std::make_unique<HIRStructInit>();
    result->position = node->position;
    result->length = node->length;
    result->structName = resolveModuleRef(node->structType->typeName);

    for (auto &arg : node->genericParams)
    {
        result->genericArgs.push_back(toRaw(arg.get()));
    }

    for (auto &member : node->memberInits)
    {
        member.second->accept(this);
        result->members.emplace_back(
            member.first,
            std::unique_ptr<HIRExpr>((HIRExpr *)nodeStack.top().release()));
        nodeStack.pop();
    }

    nodeStack.push(std::move(result));
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(VariantInitExpr *node)
{
    // `Name::X` is an enum-variant construction iff Name is a known enum;
    // otherwise it is a static method call (`Box::new(10)`) parsed through the
    // same syntax. The parser cannot tell the two apart (a stdlib enum may be
    // parsed after its first use), so dispatch here against the shared
    // knownEnums (module-internal names).
    std::string typeRef = resolveModuleRef(node->enumType->typeName);
    if (context->knownEnums.count(typeRef) == 0)
    {
        auto call = std::make_unique<HIRCall>();
        call->position = node->position;
        call->length = node->length;
        call->callKind = HIRCall::CallKind::Static;
        call->staticTypeName = typeRef;
        call->methodName = node->variantName;
        for (auto &ga : node->enumType->genericArgs)
            call->staticGenericArgs.push_back(toRaw(ga.get()));
        for (auto &arg : node->arguments)
        {
            arg->accept(this);
            call->args.emplace_back((HIRExpr *)nodeStack.top().release());
            nodeStack.pop();
        }
        nodeStack.push(std::move(call));
        return;
    }

    auto result = std::make_unique<HIRVariantInit>();
    result->position = node->position;
    result->length = node->length;
    result->enumName = typeRef;
    result->variantName = node->variantName;

    for (auto &ga : node->enumType->genericArgs)
        result->genericArgs.push_back(toRaw(ga.get()));

    for (auto &arg : node->arguments)
    {
        arg->accept(this);
        result->args.emplace_back((HIRExpr *)nodeStack.top().release());
        nodeStack.pop();
    }

    nodeStack.push(std::move(result));
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(StaticMemberCall *node)
{
    // `option<i32>::some(5)` — a turbofish enum-variant construction. Dispatch
    // on knownEnums like visit(VariantInitExpr) does.
    std::string typeRef = resolveModuleRef(node->classType->typeName);
    if (context->knownEnums.count(typeRef) > 0)
    {
        auto result = std::make_unique<HIRVariantInit>();
        result->position = node->position;
        result->length = node->length;
        result->enumName = typeRef;
        result->variantName = node->methodName;
        for (auto &ga : node->genericParams)
            result->genericArgs.push_back(toRaw(ga.get()));
        for (auto &arg : node->arguments)
        {
            arg->accept(this);
            result->args.emplace_back((HIRExpr *)nodeStack.top().release());
            nodeStack.pop();
        }
        nodeStack.push(std::move(result));
        return;
    }

    auto result = std::make_unique<HIRCall>();
    result->position = node->position;
    result->length = node->length;
    result->callKind = HIRCall::CallKind::Static;
    result->staticTypeName = typeRef;
    result->methodName = node->methodName;

    // `Type<Args>::method` — the class type's arguments (see HIRCall).
    for (auto &ga : node->classType->genericArgs)
        result->staticGenericArgs.push_back(toRaw(ga.get()));

    for (auto &arg : node->genericParams)
    {
        result->genericParams.push_back(toRaw(arg.get()));
    }

    for (auto &arg : node->arguments)
    {
        arg->accept(this);
        result->args.emplace_back((HIRExpr *)nodeStack.top().release());
        nodeStack.pop();
    }

    nodeStack.push(std::move(result));
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(MemberFunctionCall *node)
{
    auto result = std::make_unique<HIRCall>();
    result->position = node->position;
    result->length = node->length;
    result->callKind = HIRCall::CallKind::Method;
    result->methodName = node->methodName;

    node->object->accept(this);
    result->object = std::unique_ptr<HIRExpr>((HIRExpr *)nodeStack.top().release());
    nodeStack.pop();

    for (auto &arg : node->genericParams)
    {
        result->genericParams.push_back(toRaw(arg.get()));
    }

    for (auto &arg : node->arguments)
    {
        arg->accept(this);
        result->args.emplace_back((HIRExpr *)nodeStack.top().release());
        nodeStack.pop();
    }

    nodeStack.push(std::move(result));
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(FunctionCall *node)
{
    auto result = std::make_unique<HIRCall>();
    result->position = node->position;
    result->length = node->length;
    result->callKind = HIRCall::CallKind::Regular;

    node->function->accept(this);
    result->callee.reset(dynamic_cast<HIRExpr *>(nodeStack.top().release()));
    nodeStack.pop();

    for (auto &arg : node->genericParams)
    {
        result->genericParams.push_back(toRaw(arg.get()));
    }

    for (auto &arg : node->arguments)
    {
        arg->accept(this);
        result->args.emplace_back((HIRExpr *)nodeStack.top().release());
        nodeStack.pop();
    }

    nodeStack.push(std::move(result));
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(MemberAccess *node)
{
    auto result = std::make_unique<HIRMemberAccess>();
    result->position = node->position;
    result->length = node->length;
    result->memberName = node->memberName;

    node->object->accept(this);
    result->object.reset(dynamic_cast<HIRExpr *>(nodeStack.top().release()));
    nodeStack.pop();

    nodeStack.push(std::move(result));
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(IndexAccess *node)
{
    auto result = std::make_unique<HIRIndexAccess>();
    result->position = node->position;
    result->length = node->length;

    node->object->accept(this);
    result->object.reset(dynamic_cast<HIRExpr *>(nodeStack.top().release()));
    nodeStack.pop();

    node->index->accept(this);
    result->index.reset(dynamic_cast<HIRExpr *>(nodeStack.top().release()));
    nodeStack.pop();

    nodeStack.push(std::move(result));
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(DerefExpr *node)
{
    auto result = std::make_unique<HIRDeref>();
    result->position = node->position;
    result->length = node->length;

    node->operand->accept(this);
    result->operand = std::unique_ptr<HIRExpr>(dynamic_cast<HIRExpr *>(nodeStack.top().release()));
    nodeStack.pop();

    nodeStack.push(std::move(result));
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(UnaryOp *node)
{
    auto result = std::make_unique<HIRUnaryOp>();
    result->position = node->position;
    result->length = node->length;

    if (node->op == "-")
        result->opKind = HIRUnaryOp::OpKind::Neg;
    else if (node->op == "!")
        result->opKind = HIRUnaryOp::OpKind::Not;
    else if (node->op == "~")
        result->opKind = HIRUnaryOp::OpKind::BitNot;
    else
        throw std::runtime_error("HIRBuilder: unknown unary operator '" + node->op + "'");

    node->operand->accept(this);
    result->operand = std::unique_ptr<HIRExpr>(dynamic_cast<HIRExpr *>(nodeStack.top().release()));
    nodeStack.pop();

    nodeStack.push(std::move(result));
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(ArrayLiteral *node)
{
    auto result = std::make_unique<HIRArrayLiteral>();
    result->position = node->position;
    result->length = node->length;
    result->isRepeat = node->isRepeat;
    result->repeatCount = node->repeatCount;

    for (auto &e : node->elements)
    {
        e->accept(this);
        result->elements.push_back(std::unique_ptr<HIRExpr>(
            dynamic_cast<HIRExpr *>(nodeStack.top().release())));
        nodeStack.pop();
    }

    nodeStack.push(std::move(result));
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(BinaryOp *node)
{
    auto result = std::make_unique<HIRBinaryOp>();
    result->position = node->position;
    result->length = node->length;

    if (node->op == "+")
        result->opKind = HIRBinaryOp::OpKind::Add;
    else if (node->op == "-")
        result->opKind = HIRBinaryOp::OpKind::Sub;
    else if (node->op == "*")
        result->opKind = HIRBinaryOp::OpKind::Mul;
    else if (node->op == "/")
        result->opKind = HIRBinaryOp::OpKind::Div;
    else if (node->op == "%")
        result->opKind = HIRBinaryOp::OpKind::Mod;
    else if (node->op == "==")
        result->opKind = HIRBinaryOp::OpKind::Eq;
    else if (node->op == "!=")
        result->opKind = HIRBinaryOp::OpKind::Ne;
    else if (node->op == "<")
        result->opKind = HIRBinaryOp::OpKind::Lt;
    else if (node->op == ">")
        result->opKind = HIRBinaryOp::OpKind::Gt;
    else if (node->op == "<=")
        result->opKind = HIRBinaryOp::OpKind::Le;
    else if (node->op == ">=")
        result->opKind = HIRBinaryOp::OpKind::Ge;
    else if (node->op == "&&")
        result->opKind = HIRBinaryOp::OpKind::And;
    else if (node->op == "||")
        result->opKind = HIRBinaryOp::OpKind::Or;
    else if (node->op == "&")
        result->opKind = HIRBinaryOp::OpKind::BitAnd;
    else if (node->op == "|")
        result->opKind = HIRBinaryOp::OpKind::BitOr;
    else if (node->op == "^")
        result->opKind = HIRBinaryOp::OpKind::BitXor;
    else if (node->op == "<<")
        result->opKind = HIRBinaryOp::OpKind::ShiftLeft;
    else if (node->op == ">>")
        result->opKind = HIRBinaryOp::OpKind::ShiftRight;
    // `^` (BitXor) IS reachable from source: the lexer has a
    // TokenCode::CARET and getPrecedence() gives it a level between `&` and `|`.
    //
    // KNOWN LIMITATION (P13, shifts only): the `<<` and `>>` branches are
    // unreachable — the lexer has no tokens for them (they lex as two `<`/`>`
    // tokens) and getPrecedence() has no entries. They are kept so the mapping is
    // complete for the operator-overload traits (Shl/Shr lower *method* calls)
    // and for anyone constructing HIR directly. Do not treat shifts as
    // supported syntax.
    else
    {
        // Unreachable through the normal parser path, but don't silently
        // produce Add for an unknown operator.
        Logger::LogInfo logInfo;
        logInfo.code = &context->fileValue;
        logInfo.codePath = context->filePath;
        logInfo.line = node->position.line;
        logInfo.col = node->position.col;
        logInfo.length = node->length;
        logInfo.beginPosition = node->position.lineStart;
        logInfo.msg = "unknown binary operator '" + node->op + "'";
        Logger::Log(Logger::LogLevel::ERROR, logInfo);

        result->opKind = HIRBinaryOp::OpKind::Add;
    }

    node->left->accept(this);
    result->left.reset(dynamic_cast<HIRExpr *>(nodeStack.top().release()));
    nodeStack.pop();

    node->right->accept(this);
    result->right.reset(dynamic_cast<HIRExpr *>(nodeStack.top().release()));
    nodeStack.pop();

    nodeStack.push(std::move(result));
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(CastExpr *node)
{
    auto result = std::make_unique<HIRCast>();
    result->position = node->position;
    result->length = node->length;
    result->rawTargetType = toRaw(node->targetType.get());
    result->iKnow = node->iKnow; // #[i_know] statement attribute

    node->expression->accept(this);
    result->expr.reset(dynamic_cast<HIRExpr *>(nodeStack.top().release()));
    nodeStack.pop();

    nodeStack.push(std::move(result));
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(ParenExpr *node)
{
    if (node->expression)
    {
        node->expression->accept(this);
    }
}

// ---------------------------------------------------------------------------
// `expr?` — error propagation; the operand keeps its shape, sema does the
// Result typing and MIRBuilder the early return.
void HIRBuilder::visit(TryExpr *node)
{
    auto result = std::make_unique<HIRTry>();
    result->position = node->position;
    result->length = node->length;

    node->expression->accept(this);
    result->expr.reset(dynamic_cast<HIRExpr *>(nodeStack.top().release()));
    nodeStack.pop();

    nodeStack.push(std::move(result));
}

// ---------------------------------------------------------------------------
void HIRBuilder::visit(BorrowExpr *node)
{
    auto result = std::make_unique<HIRRef>();
    result->position = node->position;
    result->length = node->length;
    result->isMutable = node->isMutable;

    node->expression->accept(this);
    result->expr.reset(dynamic_cast<HIRExpr *>(nodeStack.top().release()));
    nodeStack.pop();

    nodeStack.push(std::move(result));
}
