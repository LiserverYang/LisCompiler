#include "IR/MIRVerifier.hpp"
#include "IR/BuiltinNames.hpp"
#include "IR/MIR.hpp"

#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace mir
{
namespace
{
using FunctionMap = std::unordered_map<std::string_view, const MIRFunction *>;

class BodyVerifier
{
public:
    BodyVerifier(const MIRFunction &function, VerificationStage stage, const FunctionMap &functions)
        : function_(function), stage_(stage), functions_(functions), concrete_(stage == VerificationStage::AfterMonomorphization && function.genericParams.empty())
    {
    }

    void run()
    {
        const auto &body = function_.body;
        if (body.blocks.empty())
            fail("missing entry block");
        if (body.argCount >= body.locals.size())
            fail("missing return slot or argument locals");
        if (!body.returnType)
            fail("missing return type");

        if (concrete_)
            verifyConcreteType(body.returnType);
        for (size_t i = 0; i < body.locals.size(); ++i)
        {
            const auto &local = body.locals[i];
            if (local.index != i)
                fail("local index does not match its table position");
            if (local.isArg != (i > 0 && i <= body.argCount))
                fail("argument locals are not contiguous after the return slot");
            if (!local.type)
                fail("missing type for local " + local.name);
            if (concrete_)
                verifyConcreteType(local.type);
        }
        if (concrete_ && !body.returnType->equals(body.locals.front().type))
            fail("return slot: expected " + body.returnType->toString() + ", got " + body.locals.front().type->toString());

        for (size_t i = 0; i < body.blocks.size(); ++i)
        {
            block_ = i;
            const auto &block = body.blocks[i];
            if (block.id != i)
                fail("block id does not match its table position");
            for (const auto &statement : block.stmts)
                std::visit(*this, statement);
            std::visit(*this, block.terminator);
        }
    }

    void operator()(const MIRConst &) const {}
    void operator()(const MIRCopy &value) const
    {
        verifyPlace(value.place);
    }
    void operator()(const MIRMove &value) const
    {
        verifyPlace(value.place);
    }
    void operator()(const MIRRValueUse &value) const
    {
        std::visit(*this, value.operand);
    }
    void operator()(const MIRRValueUnaryOp &value) const
    {
        std::visit(*this, value.operand);
    }
    void operator()(const MIRRValueCast &value) const
    {
        std::visit(*this, value.operand);
    }
    void operator()(const MIRRValueRef &value) const
    {
        verifyPlace(value.place);
    }
    void operator()(const MIRRValueAddrOf &value) const
    {
        verifyPlace(value.place);
    }

    void operator()(const MIRRValueBinaryOp &value) const
    {
        std::visit(*this, value.left);
        std::visit(*this, value.right);
    }

    void operator()(const MIRRValueStructInit &value) const
    {
        for (const auto &field : value.fields)
            std::visit(*this, field.second);
    }

    void operator()(const MIRRValueArrayInit &value) const
    {
        for (const auto &element : value.elements)
            std::visit(*this, element);
    }

    void operator()(const MIRStmtAssign &statement) const
    {
        verifyPlace(statement.lhs);
        std::visit(*this, statement.rhs);
        // Source-level returns write to _0 before running their scope cleanup.
        if (!concrete_)
            return;
        const auto &lhs = statement.lhs;
        const bool returns = lhs.base != PlaceBase::Global && lhs.index == 0 && lhs.projections.empty();
        verifyValue(placeType(lhs), rvalueType(statement.rhs), returns ? "return value" : "assignment");
    }

    void operator()(const MIRStmtCall &call) const
    {
        if (call.isIndirect && call.isExtern)
            fail("conflicting call kinds for " + call.funcName);
        if (!call.isIndirect)
        {
            const auto *symbol = std::get_if<MIRConst>(&call.callee);
            const auto *name = symbol && symbol->kind == MIRConst::Kind::String
                                   ? std::get_if<std::string>(&symbol->value)
                                   : nullptr;
            if (!name || name->empty() || *name != call.funcName)
                fail("invalid direct call target " + call.funcName);
        }
        if (call.dest)
            verifyPlace(*call.dest);
        std::visit(*this, call.callee);
        for (const auto &argument : call.args)
            std::visit(*this, argument);
        if (!concrete_)
            return;
        if (!call.genericParams.empty())
            fail("uninstantiated call to " + call.funcName);
        if (call.isIndirect || call.isExtern)
            verifyTypedCall(call);
        else if (classifyBuiltin(call.funcName) == BuiltinCategory::NotBuiltin)
            verifyDirectCall(call);
    }

    void operator()(const MIRStmtDrop &statement) const
    {
        verifyPlace(statement.place);
    }
    void operator()(const MIRStmtNop &) const {}

    void operator()(const MIRTermGoto &term) const
    {
        verifyTarget(term.target);
    }
    void operator()(const MIRTermBranch &term) const
    {
        std::visit(*this, term.cond);
        verifyTarget(term.thenBlock);
        verifyTarget(term.elseBlock);
    }
    void operator()(const MIRTermReturn &term) const
    {
        if (term.value)
        {
            std::visit(*this, *term.value);
            if (concrete_)
                verifyValue(function_.body.returnType, operandType(*term.value), "return value");
        }
    }
    void operator()(const MIRTermCall &term) const
    {
        (*this)(term.call);
        verifyTarget(term.normalDest);
        if (term.unwindDest)
            verifyTarget(*term.unwindDest);
    }
    void operator()(const MIRTermUnreachable &) const {}
    void operator()(const MIRTermDiverge &) const {}

private:
    const MIRFunction &function_;
    VerificationStage stage_;
    const FunctionMap &functions_;
    const bool concrete_;
    std::optional<BasicBlockId> block_;
    mutable std::unordered_set<const Type *> checkedTypes_;

    [[noreturn]] void fail(std::string_view message) const
    {
        std::string where = function_.name;
        if (block_)
            where += ", bb" + std::to_string(*block_);
        const char *stage = stage_ == VerificationStage::BeforeBorrowCheck
                                ? "before borrow checking"
                                : "after monomorphization";
        throw std::runtime_error("MIR verification failed " + std::string(stage) + " in " + where + ": " + std::string(message));
    }

    void verifyTarget(BasicBlockId target) const
    {
        if (target >= function_.body.blocks.size())
            fail("invalid target bb" + std::to_string(target));
    }

    void verifyPlace(const MIRPlace &place) const
    {
        const size_t localCount = function_.body.locals.size();
        if (place.base != PlaceBase::Global && place.index >= localCount)
            fail("invalid local index " + std::to_string(place.index));
        for (const auto &projection : place.projections)
            if (projection.kind == ProjectionKind::Index && projection.localIndex >= localCount)
                fail("invalid index projection local " + std::to_string(projection.localIndex));
    }

    const std::shared_ptr<Type> &placeType(const MIRPlace &place) const
    {
        if (place.base != PlaceBase::Global && place.projections.empty())
            return function_.body.locals[place.index].type;
        return place.type;
    }

    const std::shared_ptr<Type> &operandType(const MIROperand &operand) const
    {
        return std::visit([this](const auto &value) -> const std::shared_ptr<Type> &
            {
                if constexpr (std::is_same_v<std::decay_t<decltype(value)>, MIRConst>)
                    return value.type;
                else
                    return placeType(value.place); },
            operand);
    }

    std::shared_ptr<Type> rvalueType(const MIRRValue &rvalue) const
    {
        return std::visit([this](const auto &value) -> std::shared_ptr<Type>
            {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, MIRRValueUse>)
                    return operandType(value.operand);
                else if constexpr (std::is_same_v<T, MIRRValueCast>)
                    return value.targetType;
                else if constexpr (std::is_same_v<T, MIRRValueRef> || std::is_same_v<T, MIRRValueAddrOf>)
                {
                    const auto &base = placeType(value.place);
                    if (!base)
                        return nullptr;
                    if constexpr (std::is_same_v<T, MIRRValueRef>)
                        return std::make_shared<ReferenceType>(base, value.isMut);
                    else
                        return std::make_shared<PointerType>(base, false);
                }
                else
                    return value.type; },
            rvalue);
    }

    void verifyValue(const std::shared_ptr<Type> &expected, const std::shared_ptr<Type> &actual, const std::string &where) const
    {
        const auto *primitive = dynamic_cast<const PrimitiveType *>(actual.get());
        if ((primitive && (primitive->getPrimKind() == PrimitiveType::PrimKind::VOID || primitive->getPrimKind() == PrimitiveType::PrimKind::NEVER)) || !expected || !expected->acceptsValueOfType(actual))
            fail(where + ": expected " + (expected ? expected->toString() : "<missing type>") + ", got " + (actual ? actual->toString() : "<missing type>"));
    }

    void verifyDirectCall(const MIRStmtCall &call) const
    {
        const auto target = functions_.find(call.funcName);
        if (target == functions_.end())
            fail("unresolved direct call to " + call.funcName);

        const auto &body = target->second->body;
        if (body.argCount >= body.locals.size())
            fail("invalid signature for " + call.funcName);
        verifySignature(call, body.argCount, false, body.returnType, [&](size_t i)
            { return body.locals[i + 1].type; });
    }

    void verifyTypedCall(const MIRStmtCall &call) const
    {
        // LLVM reconstructs these signatures from the operand itself. A stale
        // place type would bypass a check against the local table alone.
        const auto &type = operandType(call.callee);
        const auto *signature = dynamic_cast<const FunctionType *>(type.get());
        if (!signature || signature->isGeneric())
            fail("invalid function type for " + call.funcName);
        verifyConcreteType(type);
        if (call.isIndirect)
        {
            const auto *copy = std::get_if<MIRCopy>(&call.callee);
            const auto *move = std::get_if<MIRMove>(&call.callee);
            if (!copy && !move)
                fail("invalid indirect call target " + call.funcName);
            const auto &stored = copy ? copy->place.type : move->place.type;
            if (!stored || !type->equals(stored))
                fail("invalid indirect call target " + call.funcName);
        }
        const auto &params = signature->getParams();
        verifySignature(call, params.size(), signature->isVarArg(), signature->getReturnType(), [&](size_t i)
            { return params[i]; });
    }

    template <class ParameterType>
    void verifySignature(const MIRStmtCall &call, size_t fixed, bool variadic, const std::shared_ptr<Type> &result, ParameterType parameterType) const
    {
        if (call.args.size() < fixed || (!variadic && call.args.size() != fixed))
            fail("call to " + call.funcName + ": expected " + (variadic ? "at least " : "") + std::to_string(fixed) + " arguments, got " + std::to_string(call.args.size()));

        for (size_t i = 0; i < fixed; ++i)
            verifyValue(parameterType(i), operandType(call.args[i]), "argument " + std::to_string(i + 1) + " of " + call.funcName);

        // C requires the caller to supply already promoted scalar arguments.
        for (size_t i = fixed; i < call.args.size(); ++i)
        {
            const auto &actual = operandType(call.args[i]);
            verifyConcreteType(actual);
            if (const auto *primitive = dynamic_cast<const PrimitiveType *>(actual.get()))
            {
                using K = PrimitiveType::PrimKind;
                const auto kind = primitive->getPrimKind();
                if (kind != K::I32 && kind != K::I64 && kind != K::F64)
                    fail("invalid variadic argument " + std::to_string(i + 1) + " of " + call.funcName);
            }
        }

        if (call.dest)
        {
            const auto &dest = placeType(*call.dest);
            // Void and never calls may carry a matching result temp with no storage.
            if (!dest || !result || !dest->equals(result))
                verifyValue(dest, result, "result of " + call.funcName);
        }
    }

    void verifyConcreteType(const std::shared_ptr<Type> &type) const
    {
        if (!type)
            fail("missing type in concrete function");
        if (!checkedTypes_.insert(type.get()).second)
            return;
        switch (type->getKind())
        {
        case Type::Kind::GenericParam:
        case Type::Kind::Self:
            fail("unresolved type " + type->toString());
        case Type::Kind::Array:
            verifyConcreteType(static_cast<const ArrayType &>(*type).getElementType());
            break;
        case Type::Kind::Reference:
            verifyConcreteType(static_cast<const ReferenceType &>(*type).getBaseType());
            break;
        case Type::Kind::Pointer:
            verifyConcreteType(static_cast<const PointerType &>(*type).getBaseType());
            break;
        case Type::Kind::Function:
        {
            const auto &signature = static_cast<const FunctionType &>(*type);
            for (const auto &parameter : signature.getParams())
                verifyConcreteType(parameter);
            verifyConcreteType(signature.getReturnType());
            break;
        }
        case Type::Kind::Custom:
        {
            const auto &custom = static_cast<const CustomType &>(*type);
            if (custom.isGeneric())
                fail("unresolved type " + custom.getName());
            for (const auto &argument : custom.getGenericArgs())
                verifyConcreteType(argument);
            break;
        }
        case Type::Kind::Primitive:
        case Type::Kind::Trait:
            break;
        }
    }
};
} // namespace

void verify(const MIRProgram &program, VerificationStage stage)
{
    FunctionMap functions;
    for (const auto &function : program.functions)
    {
        if (!function)
            throw std::runtime_error("MIR verification failed: null function");
        if (stage == VerificationStage::AfterMonomorphization && function->genericParams.empty())
            functions.try_emplace(function->name, function.get());
    }
    for (const auto &function : program.functions)
        BodyVerifier(*function, stage, functions).run();
}
} // namespace mir
