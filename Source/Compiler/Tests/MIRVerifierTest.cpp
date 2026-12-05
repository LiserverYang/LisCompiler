#include "IR/MIRVerifier.hpp"
#include "RuntimeTestFixture.hpp"

#include <stdexcept>

namespace
{
MIRProgram programWithEmptyMain()
{
    auto type = std::make_shared<PrimitiveType>(PrimitiveType::PrimKind::VOID);
    auto function = std::make_shared<MIRFunction>();
    function->name = "main";
    function->body.funcName = function->name;
    function->body.returnType = type;
    function->body.locals.push_back(MIRLocal{.index = 0, .name = "_0", .type = type});
    function->body.blocks.push_back(MIRBasicBlock{.id = 0, .label = "entry", .terminator = MIRTermReturn{}});
    return MIRProgram{.functions = {std::move(function)}};
}
} // namespace

TEST(MIRVerifierTest, RejectsInvalidControlFlowAndLocals)
{
    auto program = programWithEmptyMain();
    const auto stage = mir::VerificationStage::BeforeBorrowCheck;
    EXPECT_NO_THROW(mir::verify(program, stage));

    auto &entry = program.functions.front()->body.blocks.front();
    entry.terminator = MIRTermGoto{.target = 1};
    EXPECT_THROW(mir::verify(program, stage), std::runtime_error);

    entry.terminator = MIRTermReturn{};
    entry.stmts.emplace_back(MIRStmtDrop{.place = MIRPlace{.base = PlaceBase::Local, .index = 1}});
    EXPECT_THROW(mir::verify(program, stage), std::runtime_error);
}

TEST(MIRVerifierTest, RequiresConcreteTypesAfterMonomorphization)
{
    auto program = programWithEmptyMain();
    auto &function = *program.functions.front();
    const auto unresolved = std::make_shared<GenericParamType>("T");
    function.body.locals[0].type = unresolved;
    function.body.returnType = unresolved;

    EXPECT_NO_THROW(mir::verify(program, mir::VerificationStage::BeforeBorrowCheck));
    EXPECT_THROW(mir::verify(program, mir::VerificationStage::AfterMonomorphization), std::runtime_error);
    function.genericParams = {"T"};
    EXPECT_NO_THROW(mir::verify(program, mir::VerificationStage::AfterMonomorphization));
}

class MIRPipelineTest : public RuntimeTest, public ::testing::WithParamInterface<unsigned>
{
};

TEST_P(MIRPipelineTest, CrossModuleInstantiationPreservesOwnershipOnBothResultPaths)
{
    emitOptLevel_ = GetParam();
    ASSERT_TRUE(compileMulti(R"lis(
impt flow { checked };

let drops = 0;

struct Tracked { pub value: i32 }

impl Drop for Tracked {
    fn drop(self) { drops = drops + 1; }
}

fn forward(fail: bool) -> Result<Tracked, i32>
{
    let value = checked(Tracked { value: 7 }, fail)?;
    ret Result::Ok(value);
}

fn main() -> i32
{
    match forward(false) {
        Ok(value) => { if value.value != 7 || drops != 0 { ret 1; } },
        Err(_) => { ret 2; }
    }
    if drops != 1 { ret 3; }
    match forward(true) {
        Ok(_) => { ret 4; },
        Err(reason) => { if reason != 9 || drops != 2 { ret 5; } }
    }

    match checked(Tracked { value: 11 }, false) {
        Ok(value) => { if value.value != 11 || drops != 2 { ret 6; } },
        Err(_) => { ret 7; }
    }
    if drops != 3 { ret 8; }
    ret checked(42, false).unwrap() - 42;
}
)lis",
        {{"flow", R"lis(
impt result { Result };

fn checked<T>(value: T, fail: bool) -> Result<T, i32>
{
    if fail { ret Result::Err(9); }
    ret Result::Ok(value);
}
)lis"}}));

    const auto &program = *lastCompile_->mirProgram;
    size_t instances = 0;
    const MIRFunction *trackedInstance = nullptr;
    const MIRFunction *scalarInstance = nullptr;
    for (const auto &function : program.functions)
    {
        if (!function->name.starts_with("flow$checked_Mono_"))
            continue;
        ++instances;
        ASSERT_TRUE(function->genericParams.empty());
        ASSERT_EQ(function->body.argCount, 2u);
        if (function->body.locals[1].type->needsDrop())
        {
            ASSERT_EQ(trackedInstance, nullptr);
            trackedInstance = function.get();
        }
        else
        {
            ASSERT_EQ(scalarInstance, nullptr);
            scalarInstance = function.get();
        }
    }
    EXPECT_EQ(instances, 2u);
    ASSERT_NE(trackedInstance, nullptr);
    ASSERT_NE(scalarInstance, nullptr);

    size_t owningCalls = 0;
    size_t scalarCalls = 0;
    for (const auto &function : program.functions)
        for (const auto &block : function->body.blocks)
            for (const auto &statement : block.stmts)
            {
                const auto *call = std::get_if<MIRStmtCall>(&statement);
                if (!call)
                    continue;
                const bool takesOwnership = call->funcName == trackedInstance->name;
                if (!takesOwnership && call->funcName != scalarInstance->name)
                    continue;

                ASSERT_EQ(call->args.size(), 2u);
                const auto *callee = std::get_if<MIRConst>(&call->callee);
                ASSERT_NE(callee, nullptr);
                EXPECT_EQ(std::get<std::string>(callee->value), call->funcName);
                if (takesOwnership)
                {
                    ++owningCalls;
                    EXPECT_TRUE(std::holds_alternative<MIRMove>(call->args[0]));
                }
                else
                {
                    ++scalarCalls;
                    EXPECT_TRUE(std::holds_alternative<MIRCopy>(call->args[0]));
                }
                EXPECT_TRUE(std::holds_alternative<MIRCopy>(call->args[1]));
                EXPECT_TRUE(call->genericParams.empty());
            }
    EXPECT_EQ(owningCalls, 2u);
    EXPECT_EQ(scalarCalls, 1u);
    EXPECT_EQ(linkAndRun(), 0);
}

INSTANTIATE_TEST_SUITE_P(CodegenOptimization, MIRPipelineTest, ::testing::Values(0u, 2u));
