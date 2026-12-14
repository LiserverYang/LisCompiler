#include "IR/MIRVerifier.hpp"
#include "IR/MIRDeepCopy.hpp"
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

void expectInvalidConcreteMIR(const MIRProgram &program, std::string_view message)
{
    try
    {
        mir::verify(program, mir::VerificationStage::AfterMonomorphization);
        ADD_FAILURE() << "Expected MIR verification to fail";
    }
    catch (const std::runtime_error &error)
    {
        EXPECT_NE(std::string_view(error.what()).find(message), std::string_view::npos) << error.what();
    }
}
} // namespace

TEST(MIRDeepCopyTest, PreservesMetadataAndIsolatesMutableNodes)
{
    auto program = programWithEmptyMain();
    program.globals.push_back(MIRGlobal{.name = "port", .volatileSym = "device"});
    auto &statements = program.functions.front()->body.blocks.front().stmts;
    statements.emplace_back(MIRStmtAssign{
        .lhs = MIRPlace{.base = PlaceBase::Local,
            .index = 1,
            .projections = {{.kind = ProjectionKind::Index, .localIndex = 2, .hasConstIndex = true, .constIndex = 3}},
            .pos = {.line = 5},
            .length = 7},
        .isDeclaration = true});

    auto cloned = mir::deep_copy::copy_program(program);
    EXPECT_EQ(cloned.globals.front().volatileSym, "device");
    auto &write = std::get<MIRStmtAssign>(cloned.functions.front()->body.blocks.front().stmts.front());
    EXPECT_TRUE(write.isDeclaration);
    EXPECT_EQ(write.lhs.pos.line, 5u);
    EXPECT_EQ(write.lhs.length, 7u);
    ASSERT_EQ(write.lhs.projections.size(), 1u);
    EXPECT_TRUE(write.lhs.projections.front().hasConstIndex);
    EXPECT_EQ(write.lhs.projections.front().constIndex, 3);
    write.lhs.projections.clear();
    EXPECT_EQ(std::get<MIRStmtAssign>(statements.front()).lhs.projections.size(), 1u);
}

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

TEST(MIRVerifierTest, ChecksConcreteDirectCallSignatures)
{
    auto program = programWithEmptyMain();
    const auto i32 = std::make_shared<PrimitiveType>(PrimitiveType::PrimKind::I32);
    const auto boolean = std::make_shared<PrimitiveType>(PrimitiveType::PrimKind::BOOL);
    auto callee = std::make_shared<MIRFunction>();
    callee->name = "identity";
    callee->body = MIRBody{
        .funcName = callee->name,
        .locals = {{.index = 0, .type = i32}, {.index = 1, .type = i32, .isArg = true}},
        .argCount = 1,
        .blocks = {{.id = 0, .terminator = MIRTermReturn{}}},
        .returnType = i32};
    program.functions.push_back(callee);

    auto &caller = program.functions.front()->body;
    caller.locals.push_back(MIRLocal{.index = 1, .type = i32});
    auto &call = std::get<MIRStmtCall>(caller.blocks.front().stmts.emplace_back(MIRStmtCall{
        .dest = MIRPlace{.base = PlaceBase::Local, .index = 1, .type = i32},
        .callee = MIRConst{.kind = MIRConst::Kind::String, .value = callee->name},
        .funcName = callee->name,
        .args = {MIRConst{.kind = MIRConst::Kind::Int, .value = int64_t{1}, .type = i32}}}));
    EXPECT_NO_THROW(mir::verify(program, mir::VerificationStage::AfterMonomorphization));

    std::get<MIRConst>(call.args.front()) = MIRConst{.kind = MIRConst::Kind::Bool, .value = true, .type = boolean};
    EXPECT_NO_THROW(mir::verify(program, mir::VerificationStage::BeforeBorrowCheck));
    expectInvalidConcreteMIR(program, "main, bb0: argument 1 of identity: expected int32, got bool");
    call.args.clear();
    expectInvalidConcreteMIR(program, "call to identity: expected 1 arguments, got 0");

    call.args.push_back(MIRConst{.kind = MIRConst::Kind::Int, .value = int64_t{1}, .type = i32});
    caller.locals[1].type = boolean;
    expectInvalidConcreteMIR(program, "result of identity: expected bool, got int32");
    caller.locals[1].type = i32;
    callee->genericParams = {"T"};
    expectInvalidConcreteMIR(program, "unresolved direct call to identity");

    // The call lowering keeps implicit pointer conversions in the operand types.
    callee->genericParams.clear();
    callee->body.locals[1].type = std::make_shared<PointerType>(i32, false);
    const auto ref = std::make_shared<ReferenceType>(i32, false);
    caller.locals.push_back(MIRLocal{.index = 2, .type = ref});
    call.args.front() = MIRCopy{.place = MIRPlace{.base = PlaceBase::Local, .index = 2, .type = ref}};
    EXPECT_NO_THROW(mir::verify(program, mir::VerificationStage::AfterMonomorphization));
}

TEST(MIRVerifierTest, ChecksIndirectCallsAgainstTheLoadedFunction)
{
    auto program = programWithEmptyMain();
    auto &body = program.functions.front()->body;
    const auto i32 = std::make_shared<PrimitiveType>(PrimitiveType::PrimKind::I32);
    const auto boolean = std::make_shared<PrimitiveType>(PrimitiveType::PrimKind::BOOL);
    const auto signature = std::make_shared<FunctionType>(std::vector<std::shared_ptr<Type>>{i32}, i32);
    body.locals.push_back(MIRLocal{.index = 1, .type = signature});
    body.locals.push_back(MIRLocal{.index = 2, .type = i32});
    auto &call = std::get<MIRStmtCall>(body.blocks.front().stmts.emplace_back(MIRStmtCall{
        .dest = MIRPlace{.base = PlaceBase::Local, .index = 2, .type = i32},
        .callee = MIRCopy{.place = MIRPlace{.base = PlaceBase::Local, .index = 1, .type = signature}},
        .funcName = "callback",
        .args = {MIRConst{.kind = MIRConst::Kind::Int, .value = int64_t{42}, .type = i32}},
        .isIndirect = true}));
    EXPECT_NO_THROW(mir::verify(program, mir::VerificationStage::AfterMonomorphization));
    call.isExtern = true;
    expectInvalidConcreteMIR(program, "conflicting call kinds");
    call.isExtern = false;
    body.locals[1].type = i32;
    expectInvalidConcreteMIR(program, "invalid function type for callback");
    body.locals[1].type = signature;
    std::get<MIRCopy>(call.callee).place.type = i32;
    expectInvalidConcreteMIR(program, "invalid indirect call target callback");
    call.callee = MIRMove{.place = MIRPlace{.base = PlaceBase::Local, .index = 1, .type = signature}};
    body.locals[2].type = boolean;
    expectInvalidConcreteMIR(program, "result of callback: expected bool, got int32");
    body.locals[2].type = i32;
    call.args.front() = MIRConst{.kind = MIRConst::Kind::Bool, .value = true, .type = boolean};
    expectInvalidConcreteMIR(program, "argument 1 of callback: expected int32, got bool");
    call.args.clear();
    expectInvalidConcreteMIR(program, "call to callback: expected 1 arguments, got 0");
}

TEST(MIRVerifierTest, ChecksExternalFixedPrefixAndVariadicPromotions)
{
    auto program = programWithEmptyMain();
    auto &body = program.functions.front()->body;
    const auto i32 = std::make_shared<PrimitiveType>(PrimitiveType::PrimKind::I32);
    const auto boolean = std::make_shared<PrimitiveType>(PrimitiveType::PrimKind::BOOL);
    const std::vector<std::shared_ptr<Type>> params{i32};
    auto &call = std::get<MIRStmtCall>(body.blocks.front().stmts.emplace_back(MIRStmtCall{
        .callee = MIRConst{.kind = MIRConst::Kind::String, .value = std::string("log_event")},
        .funcName = "log_event",
        .isExtern = true}));
    expectInvalidConcreteMIR(program, "invalid function type for log_event");
    auto &type = std::get<MIRConst>(call.callee).type;
    type = std::make_shared<FunctionType>(std::vector<std::shared_ptr<Type>>{}, params, body.returnType, true);
    expectInvalidConcreteMIR(program, "expected at least 1 arguments, got 0");
    const MIRConst flag{.kind = MIRConst::Kind::Bool, .value = false, .type = boolean};
    const MIRConst number{.kind = MIRConst::Kind::Int, .value = int64_t{7}, .type = i32};
    call.args = {flag};
    expectInvalidConcreteMIR(program, "argument 1 of log_event");
    call.args = {number};
    EXPECT_NO_THROW(mir::verify(program, mir::VerificationStage::AfterMonomorphization));
    call.args.push_back(flag);
    expectInvalidConcreteMIR(program, "invalid variadic argument 2 of log_event");
    call.args.back() = number;
    EXPECT_NO_THROW(mir::verify(program, mir::VerificationStage::AfterMonomorphization));
    type = std::make_shared<FunctionType>(params, body.returnType);
    expectInvalidConcreteMIR(program, "expected 1 arguments, got 2");
}

TEST(MIRVerifierTest, ChecksLocalGlobalAndProjectedWrites)
{
    auto program = programWithEmptyMain();
    auto &body = program.functions.front()->body;
    const auto i32 = std::make_shared<PrimitiveType>(PrimitiveType::PrimKind::I32);
    const auto boolean = std::make_shared<PrimitiveType>(PrimitiveType::PrimKind::BOOL);
    body.locals.push_back(MIRLocal{.index = 1, .type = i32});
    auto &write = std::get<MIRStmtAssign>(body.blocks.front().stmts.emplace_back(MIRStmtAssign{
        .lhs = MIRPlace{.base = PlaceBase::Local, .index = 1, .type = boolean},
        .rhs = MIRRValueUse{.operand = MIRConst{.kind = MIRConst::Kind::Bool, .value = true, .type = boolean}},
        .isDeclaration = true}));
    EXPECT_NO_THROW(mir::verify(program, mir::VerificationStage::BeforeBorrowCheck));
    expectInvalidConcreteMIR(program, "assignment: expected int32, got bool");
    write.isDeclaration = false;
    write.lhs = MIRPlace{.base = PlaceBase::Global, .name = "counter", .type = i32};
    expectInvalidConcreteMIR(program, "assignment: expected int32, got bool");
    body.locals[1].type = std::make_shared<ReferenceType>(i32, true);
    write.lhs = MIRPlace{.base = PlaceBase::Local, .index = 1, .projections = {{.kind = ProjectionKind::Deref}}, .type = i32};
    expectInvalidConcreteMIR(program, "assignment: expected int32, got bool");
    write.rhs = MIRRValueUse{.operand = MIRConst{.kind = MIRConst::Kind::Int, .value = int64_t{42}, .type = i32}};
    EXPECT_NO_THROW(mir::verify(program, mir::VerificationStage::AfterMonomorphization));
}

TEST(MIRVerifierTest, ChecksReturnValuesAndImplicitReturnSlot)
{
    auto program = programWithEmptyMain();
    const auto i32 = std::make_shared<PrimitiveType>(PrimitiveType::PrimKind::I32);
    const auto boolean = std::make_shared<PrimitiveType>(PrimitiveType::PrimKind::BOOL);
    auto &body = program.functions.front()->body;
    auto &entry = body.blocks.front();
    body.returnType = i32;
    expectInvalidConcreteMIR(program, "return slot: expected int32, got void");
    body.locals.front().type = i32;

    const auto wrong = MIRConst{.kind = MIRConst::Kind::Bool, .value = true, .type = boolean};
    entry.terminator = MIRTermReturn{.value = wrong};
    expectInvalidConcreteMIR(program, "main, bb0: return value: expected int32, got bool");

    entry.terminator = MIRTermReturn{};
    auto &write = std::get<MIRStmtAssign>(entry.stmts.emplace_back(MIRStmtAssign{
        .lhs = MIRPlace{.base = PlaceBase::Local, .index = 0, .type = i32},
        .rhs = MIRRValueUse{.operand = wrong}}));
    expectInvalidConcreteMIR(program, "main, bb0: return value: expected int32, got bool");

    write.rhs = MIRRValueUse{.operand = MIRConst{.kind = MIRConst::Kind::Int, .value = int64_t{1}, .type = i32}};
    EXPECT_NO_THROW(mir::verify(program, mir::VerificationStage::AfterMonomorphization));
}

class MIRPipelineTest : public RuntimeTest, public ::testing::WithParamInterface<unsigned>
{
};

TEST_P(MIRPipelineTest, CrossModuleBorrowSummaryFollowsSelectedInput)
{
    emitOptLevel_ = GetParam();
    ASSERT_TRUE(compileMulti(R"lis(
        impt relay { forward };
        fn choose(p: &i32) -> &i32 {
            let local = 7;
            ret forward(&local, p);
        }
        fn main() -> i32 {
            let n = 42;
            ret *choose(&n) - 42;
        }
    )lis",
        {{"relay", R"lis(
            impt source { second };
            fn forward(x: &i32, y: &i32) -> &i32 { ret second(x, y); }
        )lis"},
            {"source", "fn second(x: &i32, y: &i32) -> &i32 { ret y; }"}}));
    EXPECT_EQ(linkAndRun(), 0);
}

TEST_F(RuntimeTest, CrossModuleBorrowSummaryDiagnosesEscapingArgument)
{
    std::string diagnostic;
    EXPECT_FALSE(compileMulti(R"lis(
        impt source { second };
        fn bad(p: &i32) -> &i32 {
            let local = 1;
            ret second(p, &local);
        }
        fn main() -> i32 { ret 0; }
    )lis",
        {{"source", "fn second(x: &i32, y: &i32) -> &i32 { ret y; }"}},
        &diagnostic));
    EXPECT_NE(diagnostic.find("E4007"), std::string::npos) << diagnostic;
    EXPECT_NE(diagnostic.find("second(p, &local)"), std::string::npos) << diagnostic;
}

TEST_P(MIRPipelineTest, GenericCallbackPreservesIndirectCallsAcrossInstances)
{
    emitOptLevel_ = GetParam();
    expectRun(R"lis(
        fn inc(x: i32) -> i32 { ret x + 1; }
        fn invert(x: bool) -> bool { ret !x; }
        fn apply<T>(f: fn(T) -> T, x: T) -> T { ret f(x); }
        fn main() -> i32 {
            if apply<bool>(invert, true) { ret 1; }
            ret apply<i32>(inc, 41) - 42;
        }
    )lis",
        0);
}

TEST_P(MIRPipelineTest, GenericFunctionPreservesExternalLinkName)
{
    emitOptLevel_ = GetParam();
    expectRunFfi(R"lis(
        #[link_name = "abs"] extern "C" fn cAbs(x: i32) -> i32;
        fn magnitude<T>(x: T, n: i32) -> i32 { ret cAbs(n); }
        fn main() -> i32 { ret magnitude(true, -42); }
    )lis",
        42);
}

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
