#include "IR/MIRVerifier.hpp"
#include "IR/MIR.hpp"

#include <stdexcept>
#include <string_view>
#include <unordered_set>

namespace mir
{
namespace
{
class BodyVerifier
{
public:
    BodyVerifier(const MIRFunction &function, VerificationStage stage)
        : function_(function), stage_(stage)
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

        const bool concrete = stage_ == VerificationStage::AfterMonomorphization && function_.genericParams.empty();
        if (concrete)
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
            if (concrete)
                verifyConcreteType(local.type);
        }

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
    }

    void operator()(const MIRStmtCall &call) const
    {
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
        if (stage_ == VerificationStage::AfterMonomorphization && function_.genericParams.empty() && !call.genericParams.empty())
            fail("uninstantiated call to " + call.funcName);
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
            std::visit(*this, *term.value);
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
    std::optional<BasicBlockId> block_;
    std::unordered_set<const Type *> checkedTypes_;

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
        if (place.base == PlaceBase::Local && place.index >= localCount)
            fail("invalid local index " + std::to_string(place.index));
        for (const auto &projection : place.projections)
            if (projection.kind == ProjectionKind::Index && projection.localIndex >= localCount)
                fail("invalid index projection local " + std::to_string(projection.localIndex));
    }

    void verifyConcreteType(const std::shared_ptr<Type> &type)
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
    for (const auto &function : program.functions)
    {
        if (!function)
            throw std::runtime_error("MIR verification failed: null function");
        BodyVerifier(*function, stage).run();
    }
}
} // namespace mir
