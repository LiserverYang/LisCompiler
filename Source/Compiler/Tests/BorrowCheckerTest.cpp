/**
 * Copyright 2026, LiserverYang. All rights reserved.
 * MIT License.
 *
 * Borrow-checker regression tests (Stage 1: lexical lifetimes).
 *
 * Each case compiles a small `.lis` snippet through Lexer → Parser →
 * HIRBuilder → HIRSemanticAnalyzer and asserts either that a borrow error is
 * reported (compile-fail) or that the code is accepted (compile-pass). The
 * sema's run() exit-gate is bypassed by calling visit() directly; parse errors
 * would exit via the Parser gate, so all snippets below are syntactically valid.
 */

#include <gtest/gtest.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

#ifdef _WIN32
#include <io.h>
#include <process.h>
#define dup _dup
#define dup2 _dup2
#define close _close
#else
#include <unistd.h>
#endif

#include "Core/Context.hpp"
#include "IR/HIRBuilder.hpp"
#include "IR/HIRSemanticAnalyzer.hpp"
#include "IR/MIRBorrowCheck.hpp"
#include "IR/MIRBuilder.hpp"
#include "Lexer/Lexer.hpp"
#include "Logger/Logger.hpp"
#include "Parser/Parser.hpp"

namespace
{
// Save/restore C stdout so we can read the Logger's diagnostics.
int g_savedStdout = -1;

// Scratch file holding the captured diagnostics.
//
// Two properties matter. It is keyed by PROCESS ID, because two shard binaries
// running at the same time (or a leftover from a killed run) would otherwise
// silently overwrite each other's capture. And it lives in the TEMP directory,
// never the working directory: it is removed by readCaptured(), but a test that
// dies in between — or a shard killed mid-run — used to leave
// `bc_test_out_<pid>.txt` behind in the CWD, which is the repository root when
// the suite runs from there. A dozen builds of that left ~100 files in the tree.
const char *captureFileName()
{
#ifdef _WIN32
    static const std::string name =
        (std::filesystem::temp_directory_path()
            / ("bc_test_out_" + std::to_string(_getpid()) + ".txt"))
            .string();
#else
    static const std::string name =
        (std::filesystem::temp_directory_path()
            / ("bc_test_out_" + std::to_string(getpid()) + ".txt"))
            .string();
#endif
    return name.c_str();
}

void captureStdout()
{
    fflush(stdout);
    g_savedStdout = dup(1);
    FILE *f = freopen(captureFileName(), "w", stdout);
    (void)f;
}

void restoreStdout()
{
    fflush(stdout);
    if (g_savedStdout >= 0)
    {
        dup2(g_savedStdout, 1);
        close(g_savedStdout);
        g_savedStdout = -1;
    }
}

std::string readCaptured()
{
    std::ifstream f(captureFileName());
    std::string out((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    std::remove(captureFileName());
    return out;
}
} // namespace

class BorrowCheckerTest : public ::testing::Test
{
protected:
    std::shared_ptr<Context> context;

    void SetUp() override
    {
        context = std::make_shared<Context>();
        context->filePath = "test.lis";
    }

    /// Run the pipeline to the sema (bypassing the sema exit gate) and return
    /// the captured stderr-style diagnostics.
    std::string analyze(const std::string &source)
    {
        context->fileValue = source;
        context->tokenStream.clear();
        context->program.globalStatements.clear();
        context->hirProgram.reset();

        Lexer lexer(context);
        lexer.run();
        Parser parser(context);
        // parseAll() not run(): a parse error would make run() exit(1) and kill
        // the whole test process. The error count below then reflects parse +
        // sema errors (this file only feeds syntactically valid snippets, but
        // the gate-free entry keeps the harness robust).
        parser.parseAll();
        HIRBuilder builder(context);
        builder.run();

        Logger::ResetErrorCount();
        captureStdout();
        HIRSemanticAnalyzer sema(context);
        sema.visit(context->hirProgram.get());
        // The MIR stages too: the borrow / move / definite-assignment /
        // dangling-return checks run on the MIR CFG, and this suite is their
        // oracle.
        if (Logger::GetErrorCount() == 0)
        {
            MIRBuilder mir(context);
            context->mirProgram = std::make_unique<MIRProgram>(mir.buildProgram(context->hirProgram.get()));
            if (Logger::GetErrorCount() == 0)
            {
                MIRBorrowCheck borrowCheck(context);
                borrowCheck.check();
            }
        }
        restoreStdout();
        std::string out = readCaptured();
        return out;
    }

    /// The snippet must be rejected with at least one diagnostic containing
    /// `fragment`.
    void expectError(const std::string &source, const std::string &fragment)
    {
        std::string out = analyze(source);
        EXPECT_GT(Logger::GetErrorCount(), 0) << "expected a borrow error, got none\n"
                                              << out;
        EXPECT_NE(out.find(fragment), std::string::npos)
            << "expected message containing '" << fragment << "', got:\n"
            << out;
    }

    /// The snippet must be accepted (no errors).
    void expectOk(const std::string &source)
    {
        std::string out = analyze(source);
        EXPECT_EQ(Logger::GetErrorCount(), 0) << "expected clean compile, got errors:\n"
                                              << out;
    }
};

TEST_F(BorrowCheckerTest, CopyDoesNotEndOriginalBorrow)
{
    expectError("fn f() -> i32 { let mut x = 1; let r = &x; let q = r; x = 2; ret *r; }", "E4003");
}

TEST_F(BorrowCheckerTest, ReassigningCopyKeepsOriginalLive)
{
    expectError("fn f() -> i32 { let mut x = 1; let y = 0; let r = &x; let mut q = r;"
                " q = &y; x = 2; ret *r + *q; }",
        "E4003");
}

TEST_F(BorrowCheckerTest, IncomingReferenceUsedBeforeBranchRedefinition)
{
    expectError("fn f(b: bool) -> i32 { let mut x = 1; let y = 2; let mut r = &x; x = 2;"
                " if b { let n = *r; r = &y; ret n; } ret 0; }",
        "E4003");
}

TEST_F(BorrowCheckerTest, LoanIsDeadOnSiblingEdge)
{
    expectOk("fn f(b: bool) -> i32 { let mut x = 1; let r = &x;"
             " if b { ret *r; } else { x = 3; ret x; } }");
}

TEST_F(BorrowCheckerTest, CopiesDieAfterBothLastUses)
{
    expectOk("fn f() -> i32 { let mut x = 1; let r = &x; let q = r;"
             " let n = *r + *q; x = 3; ret n + x; }");
}

TEST_F(BorrowCheckerTest, NestedReturnSelectsOnlyTheBorrowedField)
{
    expectOk("struct Pair { pub a: &i32, pub b: &i32 } struct Box { pub pair: Pair }"
             " fn id(r: &i32) -> &i32 { ret r; }"
             " fn select(p: &i32) -> &i32 { let x = 2; let box = Box { pair: Pair { a: p, b: &x } };"
             " let pair = box.pair; ret id(pair.a); }");
}

TEST_F(BorrowCheckerTest, ReturningSiblingStillRejectsLocal)
{
    expectError("struct Pair { pub a: &i32, pub b: &i32 }"
                " fn select(p: &i32) -> &i32 { let x = 2; let pair = Pair { a: p, b: &x }; ret pair.b; }",
        "does not live long enough");
}

TEST_F(BorrowCheckerTest, OverwriteReplacesOneOriginOnEveryPath)
{
    expectOk("let G = 3; struct Pair { pub a: &i32, pub b: &i32 }"
             " fn select(p: &i32, flag: bool) -> Pair { let x = 2; let mut h = Pair { a: p, b: &x };"
             " if flag { h.b = p; } else { h.b = &G; } ret h; }");
}

TEST_F(BorrowCheckerTest, ConditionalFieldOverwriteRetainsLocalOnOtherEdge)
{
    expectError("struct Pair { pub a: &i32, pub b: &i32 }"
                " fn select(p: &i32, flag: bool) -> Pair { let x = 2; let mut h = Pair { a: p, b: &x };"
                " if flag { h.b = p; } ret h; }",
        "does not live long enough");
}

TEST_F(BorrowCheckerTest, ReturningWholeCarrierStillChecksOtherFields)
{
    expectError("struct Pair { pub a: &i32, pub b: &i32 }"
                " fn select(p: &i32) -> Pair { let x = 2; let mut h = Pair { a: &x, b: &x };"
                " h.b = p; ret h; }",
        "does not live long enough");
}

TEST_F(BorrowCheckerTest, ProjectedWriteTransfersLoanIntoNewField)
{
    expectError("struct Pair { pub a: &i32, pub b: &i32 }"
                " fn f() -> i32 { let mut x = 1; let y = 2; let mut h = Pair { a: &y, b: &y };"
                " h.b = &x; x = 3; ret *h.b; }",
        "E4003");
}

TEST_F(BorrowCheckerTest, OverwritingOneFieldReleasesOnlyItsLoan)
{
    expectOk("struct Pair { pub a: &i32, pub b: &i32 }"
             " fn f() -> i32 { let mut x = 1; let y = 2; let mut h = Pair { a: &x, b: &y };"
             " h.a = &y; x = 3; ret *h.a + *h.b; }");
    expectError("struct Pair { pub a: &i32, pub b: &i32 }"
                " fn f() -> i32 { let mut x = 1; let y = 2; let mut h = Pair { a: &x, b: &x };"
                " h.a = &y; x = 3; ret *h.b; }",
        "E4003");
}

TEST_F(BorrowCheckerTest, ExtractingReferenceDoesNotCarrySiblingLoan)
{
    expectOk("struct Pair { pub a: &i32, pub b: &i32 }"
             " fn f() -> i32 { let mut x = 1; let y = 2; let h = Pair { a: &x, b: &y };"
             " let r = h.b; x = 3; ret *r; }");
}

TEST_F(BorrowCheckerTest, PassingFieldThroughCallKeepsSelectedLoan)
{
    expectError("struct Pair { pub a: &i32, pub b: &i32 }"
                " fn id(x: &i32) -> &i32 { ret x; }"
                " fn f() -> i32 { let mut x = 1; let y = 2; let h = Pair { a: &y, b: &x };"
                " let r = id(h.b); x = 3; ret *r; }",
        "E4003");
}

TEST_F(BorrowCheckerTest, ReferenceToReferenceKeepsInnerLoan)
{
    expectError("fn f() -> i32 { let mut x = 1; let p = &x; let q = &p; x = 2; ret **q; }", "E4003");
}

TEST_F(BorrowCheckerTest, ReborrowThroughParameterAllowsSiblingWrite)
{
    expectOk("struct H { pub a: i32, pub b: i32 }"
             " fn f(h: &mut H) -> i32 { let r = &h.a; h.b = 2; ret *r; }");
}

TEST_F(BorrowCheckerTest, DisjointMutableReborrowsThroughLocal)
{
    expectOk("struct H { pub a: i32, pub b: i32 }"
             " fn f() -> i32 { let mut h = H { a: 1, b: 2 }; let p = &mut h;"
             " let a = &mut p.a; let b = &mut p.b; *a = 3; *b = 4; ret h.a + h.b; }");
}

TEST_F(BorrowCheckerTest, CallResultFreezesOnlySelectedNestedProjection)
{
    expectOk("struct H { pub a: i32, pub b: i32 } struct W { pub h: &mut H }"
             " fn id(x: &i32) -> &i32 { ret x; }"
             " fn f(w: &mut W) -> i32 { let r = id(&w.h.a); w.h.b = 2; ret *r; }");
    expectError("struct H { pub a: i32, pub b: i32 } struct W { pub h: &mut H }"
                " fn id(x: &i32) -> &i32 { ret x; }"
                " fn f(w: &mut W) -> i32 { let r = id(&w.h.a); w.h.a = 2; ret *r; }",
        "E4003");
}

TEST_F(BorrowCheckerTest, MutableReborrowBlocksParentRead)
{
    expectError("struct H { pub a: i32 } fn f(h: &mut H) -> i32 { let r = &mut h.a;"
                " let old = h.a; *r = 3; ret old; }",
        "E4002");
}

TEST_F(BorrowCheckerTest, ReturnedReferenceKeepsParameterBorrowed)
{
    expectError("struct H { pub n: i32 } fn get(x: &H) -> &i32 { ret &x.n; }"
                " fn f(h: &mut H) -> i32 { let r = get(h); h.n = 4; ret *r; }",
        "E4003");
    expectOk("struct H { pub n: i32 } fn get(x: &H) -> &i32 { ret &x.n; }"
             " fn f(h: &mut H) -> i32 { let r = get(h); let old = *r; h.n = 4; ret old; }");
}

TEST_F(BorrowCheckerTest, DeepCarrierCannotHideEscapingReference)
{
    const std::string types = "struct A { pub r: &i32 } struct B { pub a: A } struct C { pub b: B }"
                              " struct D { pub c: C } struct E { pub d: D }";
    expectError(types + " fn f() -> E { let x = 1; ret E { d: D { c: C { b: B { a: A { r: &x } } } } }; }",
        "does not live long enough");
    expectOk(types + " fn f(x: &i32) -> E { ret E { d: D { c: C { b: B { a: A { r: x } } } } }; }");
}

TEST_F(BorrowCheckerTest, SummarySelectsOnlyReturnedParameter)
{
    const std::string second = "fn second(a: &i32, b: &i32) -> &i32 { ret b; }";
    expectOk(second + " fn f(p: &i32) -> &i32 { let x = 0; ret second(&x, p); }");
    expectError(second + " fn f(p: &i32) -> &i32 { let x = 0; ret second(p, &x); }", "E4007");
    expectOk(second + " fn f() -> i32 { let mut x = 1; let y = 2; let r = second(&x, &y); x = 3; ret *r; }");
    expectError(second + " fn f() -> i32 { let x = 1; let mut y = 2; let r = second(&x, &y); y = 3; ret *r; }", "E4003");
}

TEST_F(BorrowCheckerTest, SummaryTracksMethodReturningNonReceiver)
{
    const std::string method = "struct S { pub v: i32 } impl S { fn get(self: &S, x: &i32) -> &i32 { ret x; } }";
    expectOk(method + " fn f(x: &i32) -> &i32 { let s = S { v: 0 }; ret s.get(x); }");
    expectError(method + " fn f(s: &S) -> &i32 { let x = 1; ret s.get(&x); }", "E4007");
}

TEST_F(BorrowCheckerTest, SummaryComposesInputAndOutputFieldPaths)
{
    const std::string funcs = "struct Pair { pub a: &i32, pub b: &i32 }"
                              " fn flip(p: Pair) -> Pair { ret Pair { a: p.b, b: p.a }; }"
                              " fn make(a: &i32, b: &i32) -> Pair { ret Pair { a: a, b: b }; }";
    expectOk(funcs + " fn f(p: &i32) -> &i32 { let x = 1; ret flip(make(&x, p)).a; }");
    expectError(funcs + " fn f(p: &i32) -> &i32 { let x = 1; ret flip(make(&x, p)).b; }", "E4007");
    expectOk(funcs + " fn f() -> i32 { let mut x = 1; let y = 2; let r = flip(make(&x, &y)).a; x = 2; ret *r; }");
    expectError(funcs + " fn f() -> i32 { let mut x = 1; let y = 2; let r = flip(make(&x, &y)).b; x = 2; ret *r; }", "E4003");
}

TEST_F(BorrowCheckerTest, SummaryUnionsAllReturnPaths)
{
    const std::string choose = "fn pick(a: &i32, b: &i32, flag: bool) -> &i32 { if flag { ret a; } ret b; }";
    expectError(choose + " fn f(p: &i32, b: bool) -> &i32 { let x = 1; ret pick(p, &x, b); }", "E4007");
    expectError(choose + " fn f(p: &i32, b: bool) -> &i32 { let x = 1; ret pick(&x, p, b); }", "E4007");
    expectError(choose + " fn f(b: bool) -> i32 { let mut x = 1; let y = 2; let r = pick(&x, &y, b); x = 3; ret *r; }", "E4003");
}

TEST_F(BorrowCheckerTest, SummaryDistinguishesStaticFromUnknown)
{
    expectOk("let G = 1; fn fixed(x: &i32) -> &i32 { ret &G; }"
             " fn f() -> &i32 { let x = 2; ret fixed(&x); }");
    expectError("fn f(cb: fn(&i32, &i32) -> &i32, p: &i32) -> &i32 { let x = 2; ret cb(&x, p); }", "E4007");
}

TEST_F(BorrowCheckerTest, SummaryConvergesAcrossMutualRecursion)
{
    const std::string funcs = "fn a(x: &i32, y: &i32, n: i32) -> &i32 { ret b(y, x, n); }"
                              " fn b(x: &i32, y: &i32, n: i32) -> &i32 { if n == 0 { ret x; } ret a(y, x, n - 1); }";
    expectOk(funcs + " fn f(p: &i32) -> &i32 { let x = 0; ret a(&x, p, 1); }");
    expectError(funcs + " fn f(p: &i32) -> &i32 { let x = 0; ret a(p, &x, 1); }", "E4007");
}

// ── P2 regression: SelfType interning must not drop receiver mutability ───────
// createSelf was keyed by trait name only, so a trait mixing `&self` and
// `&mut self` shared ONE SelfType: the `&mut self` method's receiver lost its
// mutability, and the conformance check compared its `&mut S` param against a
// `&S` expected type → false "param type mismatch" on valid code.

TEST_F(BorrowCheckerTest, TraitWithMixedReceiverKinds)
{
    expectOk("trait Mixed { fn read(self: &Self) -> i32; fn write(self: &mut Self, v: i32); }"
             " struct S { pub v: i32 } impl Mixed for S {"
             " fn read(self: &S) -> i32 { ret self.v; }"
             " fn write(self: &mut S, v: i32) { self.v = v; } }"
             " fn main() -> i32 { let mut s = S { v: 1 }; s.write(5); ret s.read(); }");
}

TEST_F(BorrowCheckerTest, TraitSharedReceiverCannotWrite)
{
    // After the P2 fix the `&self` receiver is genuinely shared — writing
    // through it must still be rejected (locked semantics: write through a
    // shared reference is forbidden).
    expectError("trait Mixed { fn read(self: &Self) -> i32; fn write(self: &mut Self, v: i32); }"
                " struct S { pub v: i32 } impl Mixed for S {"
                " fn read(self: &S) -> i32 { self.v = 5; ret self.v; }"
                " fn write(self: &mut S, v: i32) { self.v = v; } }"
                " fn main() -> i32 { ret 0; }",
        "immutable");
}

// ── aliasing rules ─────────────────────────────────────────────────────────────

TEST_F(BorrowCheckerTest, SharedThenMutBorrow)
{
    // Under NLL an UNUSED first borrow is dead, so `&mut x` after it is legal;
    // using the first borrow after the conflict keeps it live → conflict.
    expectError("struct S { pub v: i32 } fn main() { let x = S { v: 1 }; let a = &x; let b = &mut x; let t = a.v; }",
        "already borrowed");
}

TEST_F(BorrowCheckerTest, MutThenSharedBorrow)
{
    expectError("struct S { pub v: i32 } fn main() { let x = S { v: 1 }; let a = &mut x; let b = &x; let t = a.v; }",
        "borrowed as mutable");
}

TEST_F(BorrowCheckerTest, TwoMutBorrows)
{
    expectError("struct S { pub v: i32 } fn main() { let x = S { v: 1 }; let a = &mut x; let b = &mut x; let t = a.v; }",
        "already borrowed");
}

TEST_F(BorrowCheckerTest, UnusedSharedBorrowDoesNotBlock)
{
    // NLL: an unused borrow's lifetime ends at its creation.
    expectOk("struct S { pub v: i32 } fn main() { let x = S { v: 1 }; let a = &x; let b = &mut x; ret 0; }");
}

TEST_F(BorrowCheckerTest, TwoSharedBorrows)
{
    expectOk("struct S { pub v: i32 } fn main() { let x = S { v: 1 }; let a = &x; let b = &x; ret 0; }");
}

// ── mutate / move while borrowed ───────────────────────────────────────────────

TEST_F(BorrowCheckerTest, AssignWholeWhileBorrowed)
{
    // The borrow is live because r is used AFTER the write → the write is blocked.
    expectError("struct S { pub v: i32 } fn main() { let mut x = S { v: 1 }; let r = &x; x = S { v: 2 }; let t = r.v; }",
        "because it is borrowed");
}

TEST_F(BorrowCheckerTest, AssignWholeAfterBorrowDead)
{
    // NLL: r's borrow is dead (r never used), so the write is legal.
    expectOk("struct S { pub v: i32 } fn main() { let mut x = S { v: 1 }; let r = &x; x = S { v: 2 }; ret x.v; }");
}

TEST_F(BorrowCheckerTest, AssignFieldWhileBorrowed)
{
    expectError("struct S { pub v: i32 } fn main() { let mut x = S { v: 1 }; let r = &x; x.v = 5; let t = r.v; }",
        "because it is borrowed");
}

TEST_F(BorrowCheckerTest, MoveWhileDeadBorrowAllowed)
{
    // DECISION: a move only conflicts with a borrow that is still
    // LIVE. `r` is never used again, so the borrow is over by the time x moves
    // and nothing can dangle — the MIR checker follows the reference's live
    // range (true NLL; Rust accepts this too).
    expectOk("struct S { pub v: i32 } fn main() { let x = S { v: 1 }; let r = &x; let y = x; }");
}

TEST_F(BorrowCheckerTest, MutateThroughMutBorrow)
{
    expectOk("struct S { pub v: i32 } fn main() { let mut x = S { v: 1 }; let r = &mut x; r.v = 5; ret r.v; }");
}

TEST_F(BorrowCheckerTest, ReadThroughSharedBorrow)
{
    expectOk("struct S { pub v: i32 } fn main() { let x = S { v: 7 }; let r = &x; ret r.v; }");
}

TEST_F(BorrowCheckerTest, WriteThroughSharedBorrow)
{
    // Writing through a shared reference is forbidden by mutability.
    expectError("struct S { pub v: i32 } fn main() { let x = S { v: 1 }; let r = &x; r.v = 5; }",
        "immutable");
}

// ── borrow of a moved value ────────────────────────────────────────────────────

TEST_F(BorrowCheckerTest, BorrowMovedValue)
{
    expectError("struct S { pub v: i32 } fn main() { let x = S { v: 1 }; let y = x; let r = &x; }",
        "cannot borrow moved value");
}

// ── borrow lifetimes: statement / block ────────────────────────────────────────

TEST_F(BorrowCheckerTest, TemporaryBorrowsDoNotConflict)
{
    // Two temporary borrows in separate statements must not conflict.
    expectOk("struct S { pub v: i32 } fn f(s: &S) -> i32 { ret s.v; } fn g(s: &mut S) { s.v = 9; }"
             " fn main() { let mut x = S { v: 1 }; let a = f(&x); g(&mut x); ret x.v; }");
}

TEST_F(BorrowCheckerTest, VariableBorrowLivesToBlockEnd)
{
    // A promoted variable borrow lives until the block ends.
    expectOk("struct S { pub v: i32 } fn main() { let x = S { v: 1 }; let r = &x; let t = r.v; }");
}

TEST_F(BorrowCheckerTest, NllBorrowEndsAtLastUse)
{
    // `r`'s borrow ends at its last use (`r.v`), so the later `&mut x` is fine.
    expectOk("struct S { pub v: i32 } fn main() { let mut x = S { v: 1 }; let r = &x; let v = r.v; let s = &mut x; s.v = 9; ret v; }");
}

TEST_F(BorrowCheckerTest, NllMutBorrowEndsBeforeRead)
{
    expectOk("struct S { pub v: i32 } fn main() { let mut x = S { v: 1 }; let r = &mut x; r.v = 5; ret x.v; }");
}

TEST_F(BorrowCheckerTest, NllBorrowLiveWhenHolderUsedAfter)
{
    // r is used AFTER the conflict → its borrow is live → conflict.
    expectError("struct S { pub v: i32 } fn main() { let x = S { v: 1 }; let r = &x; let s = &mut x; let t = r.v; }",
        "already borrowed");
}

TEST_F(BorrowCheckerTest, NllReadThenWrite)
{
    expectOk("struct S { pub v: i32 } fn main() { let mut x = S { v: 1 }; let r = &x; let v = r.v; x.v = 5; ret v; }");
}

TEST_F(BorrowCheckerTest, NllMoveAfterHolderLastUseAllowed)
{
    // DECISION: the borrow ends at the holder's last use (`r.v`),
    // so the move afterwards is safe. See MoveWhileDeadBorrowAllowed.
    expectOk("struct S { pub v: i32 } fn main() { let x = S { v: 1 }; let r = &x; let v = r.v; let y = x; }");
}

TEST_F(BorrowCheckerTest, NllMoveOfUnusedBorrowAllowed)
{
    // Same decision as MoveWhileDeadBorrowAllowed, with the reference never used
    // at all: nll liveness leaves the borrow live nowhere.
    expectOk("struct S { pub v: i32 } fn main() { let x = S { v: 1 }; let r = &x; let y = x; }");
}

TEST_F(BorrowCheckerTest, BorrowEndsAtBlockExit)
{
    expectOk("struct S { pub v: i32 } fn main() { let mut x = S { v: 1 };"
             " { let r = &x; let t = r.v; } x.v = 5; ret x.v; }");
}

TEST_F(BorrowCheckerTest, BorrowInIfBranchEnds)
{
    expectOk("struct S { pub v: i32 } fn main() { let mut x = S { v: 1 };"
             " let c: bool = false; if c == true { let r = &x; let t = r.v; } x.v = 5; ret x.v; }");
}

// ── method receivers ───────────────────────────────────────────────────────────

TEST_F(BorrowCheckerTest, MutSelfOnImmutable)
{
    expectError("struct S { pub v: i32 } impl S { fn set(self: &mut S, v: i32) { self.v = v; } }"
                " fn main() { let x = S { v: 1 }; x.set(5); }",
        "as mutable because it is not mutable");
}

TEST_F(BorrowCheckerTest, MutSelfOnMutable)
{
    expectOk("struct S { pub v: i32 } impl S { fn set(self: &mut S, v: i32) { self.v = v; } fn get(self: &S) -> i32 { ret self.v; } }"
             " fn main() { let mut x = S { v: 1 }; x.set(5); ret x.get(); }");
}

TEST_F(BorrowCheckerTest, ReceiverBorrowEndsAtStatement)
{
    // `x.get()` borrows x for the statement; `x.set(5)` afterwards is legal.
    expectOk("struct S { pub v: i32 } impl S { fn set(self: &mut S, v: i32) { self.v = v; } fn get(self: &S) -> i32 { ret self.v; } }"
             " fn main() { let mut x = S { v: 1 }; let a = x.get(); x.set(5); ret x.v; }");
}

// ── loops ──────────────────────────────────────────────────────────────────────

TEST_F(BorrowCheckerTest, LoopBodyBorrowEndsAtIterationEnd)
{
    expectOk("struct S { pub v: i32 } fn main() { let mut x = S { v: 1 }; let c: bool = false;"
             " while c == true { let r = &x; let t = r.v; } x.v = 5; ret x.v; }");
}

TEST_F(BorrowCheckerTest, ConflictingBorrowsInsideLoop)
{
    // a is used AFTER b → a's borrow is live at the &mut x → conflict.
    expectError("struct S { pub v: i32 } fn main() { let x = S { v: 1 }; let c: bool = false;"
                " while c == true { let a = &x; let b = &mut x; let t = a.v; } }",
        "already borrowed");
}

TEST_F(BorrowCheckerTest, OuterBorrowSurvivesLoop)
{
    // r is used after the loop → its borrow is live at the write → conflict.
    expectError("struct S { pub v: i32 } fn main() { let mut x = S { v: 1 }; let r = &mut x;"
                " let c: bool = false; while c == true { r.v = 1; } x.v = 5; let t = r.v; }",
        "because it is borrowed");
}

// ── regression: the borrow checker must not reject valid existing patterns ─────

TEST_F(BorrowCheckerTest, NoBorrowsCompiles)
{
    expectOk("struct S { pub v: i32 } fn main() { let mut x = S { v: 1 }; x.v = 2; ret x.v; }");
}

TEST_F(BorrowCheckerTest, GlobalCounterStillWorks)
{
    expectOk("let counter = 0; fn bump() { counter = counter + 1; } fn main() -> i32 { ret counter; }");
}

// ── Stage 3: dangling / escape analysis ────────────────────────────────────────

TEST_F(BorrowCheckerTest, RetLocalRef)
{
    expectError("fn f() -> &i32 { let x = 5; ret &x; } fn main() { ret 0; }",
        "does not live long enough");
}

TEST_F(BorrowCheckerTest, RetLocalRefViaVar)
{
    expectError("fn f() -> &i32 { let x = 5; let r = &x; ret r; } fn main() { ret 0; }",
        "does not live long enough");
}

TEST_F(BorrowCheckerTest, RetLocalStructField)
{
    expectError("struct S { pub v: i32 } fn f() -> &i32 { let s = S { v: 1 }; ret &s.v; } fn main() { ret 0; }",
        "does not live long enough");
}

TEST_F(BorrowCheckerTest, RetByValueParamRef)
{
    // A by-value param is a callee-frame copy; a reference into it dangles.
    expectError("struct S { pub v: i32 } fn f(s: S) -> &i32 { ret &s.v; } fn main() { ret 0; }",
        "does not live long enough");
}

TEST_F(BorrowCheckerTest, RetStructInitWithLocalRef)
{
    expectError("struct H { pub r: &i32 } fn f() -> H { let x = 5; ret H { r: &x }; } fn main() { ret 0; }",
        "does not live long enough");
}

TEST_F(BorrowCheckerTest, RetLocalStructWithLocalRef)
{
    expectError("struct H { pub r: &i32 } fn f() -> H { let x = 5; let h = H { r: &x }; ret h; } fn main() { ret 0; }",
        "does not live long enough");
}

TEST_F(BorrowCheckerTest, RetLocalStructRefFieldValue)
{
    expectError("struct H { pub r: &i32 } fn f() -> &i32 { let x = 5; let h = H { r: &x }; ret h.r; } fn main() { ret 0; }",
        "does not live long enough");
}

TEST_F(BorrowCheckerTest, ReassignedRefVarEscapes)
{
    // r initially points at a global, then is re-pointed at a local; the return
    // must be rejected (a re-assignment refreshes the origin).
    expectError("let G = 1; fn f() -> &i32 { let x = 5; let mut r: &i32 = &G; r = &x; ret r; } fn main() { ret 0; }",
        "does not live long enough");
}

TEST_F(BorrowCheckerTest, ReassignedRefFieldEscapes)
{
    expectError("let G = 1; struct H { pub r: &i32 } fn f() -> H { let x = 5; let mut h = H { r: &G }; h.r = &x; ret h; } fn main() { ret 0; }",
        "does not live long enough");
}

// ── Stage 3: legal patterns that must keep compiling ───────────────────────────

TEST_F(BorrowCheckerTest, RetParamRef)
{
    expectOk("fn f(p: &i32) -> &i32 { ret p; } fn main() { ret 0; }");
}

TEST_F(BorrowCheckerTest, RetThroughParamRef)
{
    expectOk("struct S { pub v: i32 } fn f(p: &S) -> &i32 { ret &p.v; } fn main() { ret 0; }");
}

TEST_F(BorrowCheckerTest, RetSelfField)
{
    expectOk("struct S { pub v: i32 } impl S { fn get(self: &S) -> &i32 { ret &self.v; } }"
             " fn main() { let s = S { v: 1 }; let r = s.get(); ret 0; }");
}

TEST_F(BorrowCheckerTest, RetGlobalRef)
{
    expectOk("let G = 5; fn f() -> &i32 { ret &G; } fn main() { ret 0; }");
}

TEST_F(BorrowCheckerTest, RetCopiedParamRef)
{
    expectOk("fn f(p: &i32) -> &i32 { let q = p; ret q; } fn main() { ret 0; }");
}

TEST_F(BorrowCheckerTest, RetStringLiteral)
{
    // String literals live in static storage → safe to return.
    expectOk("fn f() -> &i8 { ret \"hi\"; } fn main() { ret 0; }");
}

TEST_F(BorrowCheckerTest, RetStructRefFieldFromParam)
{
    expectOk("struct H { pub r: &i32 } fn f(p: &i32) -> H { ret H { r: p }; } fn main() { ret 0; }");
}

TEST_F(BorrowCheckerTest, RetThroughParamRefField)
{
    expectOk("struct H { pub r: &i32 } fn f(p: &H) -> &i32 { ret p.r; } fn main() { ret 0; }");
}

TEST_F(BorrowCheckerTest, RetStructRefFieldFromGlobal)
{
    expectOk("let G = 1; struct H { pub r: &i32 } fn f() -> H { let h = H { r: &G }; ret h; } fn main() { ret 0; }");
}

TEST_F(BorrowCheckerTest, BranchJoinRetainsPossibleLocalBorrow)
{
    expectError("let G = 1; fn select(b: bool) -> &i32 { let x = 2; let mut r = &G;"
                " if b { r = &x; } else { r = &G; } ret r; }",
        "does not live long enough");
    expectOk("let G = 1; fn select(b: bool) -> &i32 { let x = 2; let mut r = &x;"
             " if b { r = &G; } else { r = &G; } ret r; }");
}

TEST_F(BorrowCheckerTest, ReturnedBorrowMustMatchCallContract)
{
    expectOk("fn choose(a: &i32, b: &i32) -> &i32 { ret b; }");
    expectOk("struct S { pub v: i32 } impl S { fn get(self: &S, other: &i32) -> &i32 { ret other; } }");
    expectOk("struct S { pub v: i32 } impl S { fn get(self: &S, other: &i32) -> &i32 { ret &self.v; } }");
    expectError("fn id(p: &i32) -> &i32 { ret p; } fn f() -> &i32 { let local = 1; ret id(&local); }",
        "does not live long enough");
}

// ── Stage 4: field precision (disjoint fields coexist) ─────────────────────────

TEST_F(BorrowCheckerTest, DisjointSharedThenMut)
{
    // `&p.a` + `&mut p.b`: disjoint fields coexist.
    expectOk("struct S { pub a: i32, pub b: i32 } fn main() { let mut p = S { a: 1, b: 2 };"
             " let r = &p.a; let s = &mut p.b; let t = r; ret 0; }");
}

TEST_F(BorrowCheckerTest, DisjointTwoMut)
{
    expectOk("struct S { pub a: i32, pub b: i32 } fn main() { let mut p = S { a: 1, b: 2 };"
             " let r = &mut p.a; let s = &mut p.b; let t = r; ret 0; }");
}

TEST_F(BorrowCheckerTest, SameFieldMutConflict)
{
    expectError("struct S { pub a: i32, pub b: i32 } fn main() { let mut p = S { a: 1, b: 2 };"
                " let r = &p.a; let s = &mut p.a; let t = r; ret 0; }",
        "already borrowed");
}

TEST_F(BorrowCheckerTest, WholeVsFieldConflict)
{
    // `&p` (whole) borrows every field → `&mut p.a` conflicts (ancestor/descendant).
    expectError("struct S { pub a: i32, pub b: i32 } fn main() { let mut p = S { a: 1, b: 2 };"
                " let r = &p; let s = &mut p.a; let t = r.a; ret 0; }",
        "already borrowed");
}

TEST_F(BorrowCheckerTest, WriteDisjointFieldOk)
{
    expectOk("struct S { pub a: i32, pub b: i32 } fn main() { let mut p = S { a: 1, b: 2 };"
             " let r = &p.a; p.b = 5; let t = r; ret 0; }");
}

TEST_F(BorrowCheckerTest, WriteSameFieldBlocked)
{
    expectError("struct S { pub a: i32, pub b: i32 } fn main() { let mut p = S { a: 1, b: 2 };"
                " let r = &p.a; p.a = 5; let t = r; ret 0; }",
        "because it is borrowed");
}

TEST_F(BorrowCheckerTest, WriteWholeBlocked)
{
    expectError("struct S { pub a: i32, pub b: i32 } fn main() { let mut p = S { a: 1, b: 2 };"
                " let r = &p; p = S { a: 9, b: 9 }; let t = r.a; ret 0; }",
        "because it is borrowed");
}

TEST_F(BorrowCheckerTest, MoveDisjointFieldWhileBorrowed)
{
    // Moving a non-Copy sibling field while p.a is borrowed is allowed (disjoint).
    expectOk("struct Inner { pub v: i32 } struct S { pub a: Inner, pub b: Inner } fn main() {"
             " let mut p = S { a: Inner{v:1}, b: Inner{v:2} };"
             " let r = &p.a; let v = p.b; let t = r; ret 0; }");
}

// ── NLL field precision ────────────────────────────────────────────────────────

TEST_F(BorrowCheckerTest, NllBorrowEndsAtCopy)
{
    // r's borrow ends at `let v = r`, so `&mut p.a` afterwards is fine.
    expectOk("struct S { pub a: i32, pub b: i32 } fn main() { let mut p = S { a: 1, b: 2 };"
             " let r = &p.a; let v = r; let s = &mut p.a; ret 0; }");
}

TEST_F(BorrowCheckerTest, NllDescendantAfterDeath)
{
    // r (borrow of p.inner) dies at `let v = r`; the descendant `&mut p.inner.v` is fine.
    expectOk("struct I { pub a: i32, pub v: i32 } struct S { pub inner: I, pub other: i32 } fn main() {"
             " let mut p = S { inner: I { a: 1, v: 2 }, other: 3 };"
             " let r = &p.inner; let v = r; let s = &mut p.inner.v; ret 0; }");
}

TEST_F(BorrowCheckerTest, NllAncestorLiveConflict)
{
    // r (borrow of p.inner) is used AFTER the descendant borrow → still live → conflict.
    expectError("struct I { pub a: i32, pub v: i32 } struct S { pub inner: I, pub other: i32 } fn main() {"
                " let mut p = S { inner: I { a: 1, v: 2 }, other: 3 };"
                " let r = &p.inner; let s = &mut p.inner.v; let t = r.a; ret 0; }",
        "already borrowed");
}

// ── deep field paths ───────────────────────────────────────────────────────────

TEST_F(BorrowCheckerTest, DeepDisjointFields)
{
    expectOk("struct I { pub x: i32, pub y: i32 } struct S { pub inner: I, pub other: i32 } fn main() {"
             " let mut p = S { inner: I { x: 1, y: 2 }, other: 3 };"
             " let r = &p.inner.x; let s = &mut p.inner.y; let t = r; ret 0; }");
}

TEST_F(BorrowCheckerTest, CrossLevelDisjoint)
{
    expectOk("struct I { pub x: i32, pub y: i32 } struct S { pub inner: I, pub other: i32 } fn main() {"
             " let mut p = S { inner: I { x: 1, y: 2 }, other: 3 };"
             " let r = &p.inner.x; let s = &mut p.other; let t = r; ret 0; }");
}

TEST_F(BorrowCheckerTest, DescendantVsAncestor)
{
    expectError("struct I { pub x: i32, pub y: i32 } struct S { pub inner: I, pub other: i32 } fn main() {"
                " let mut p = S { inner: I { x: 1, y: 2 }, other: 3 };"
                " let r = &p.inner.x; let s = &mut p.inner; let t = r; ret 0; }",
        "already borrowed");
}

// ── re-borrow precision ────────────────────────────────────────────────────────

TEST_F(BorrowCheckerTest, ReborrowDisjointOk)
{
    // `&r` borrows the binding r (root=r); it does not touch p.b.
    expectOk("struct S { pub a: i32, pub b: i32 } fn main() { let mut p = S { a: 1, b: 2 };"
             " let r = &mut p.a; let s = &r; let u = s; let t = &mut p.b; ret 0; }");
}

TEST_F(BorrowCheckerTest, ReborrowLiveConflict)
{
    // r's p.a borrow is live (r used after `&mut p.a`) → conflict.
    expectError("struct S { pub a: i32, pub b: i32 } fn main() { let mut p = S { a: 1, b: 2 };"
                " let r = &mut p.a; let s = &r; let t = &mut p.a; let u = r; ret 0; }",
        "already borrowed");
}

// ── borrow-after-move field precision ──────────────────────────────────────────

TEST_F(BorrowCheckerTest, BorrowSiblingAfterMove)
{
    // Moving p.b then borrowing the DISJOINT p.a is legal.
    expectOk("struct Inner { pub v: i32 } struct S { pub a: Inner, pub b: Inner } fn main() {"
             " let mut p = S { a: Inner{v:1}, b: Inner{v:2} };"
             " let v = p.b; let r = &p.a; let t = r; ret 0; }");
}

TEST_F(BorrowCheckerTest, BorrowMovedFieldRejected)
{
    expectError("struct Inner { pub v: i32 } struct S { pub a: Inner, pub b: Inner } fn main() {"
                " let mut p = S { a: Inner{v:1}, b: Inner{v:2} };"
                " let v = p.b; let r = &p.b; ret 0; }",
        "cannot borrow moved value");
}

TEST_F(BorrowCheckerTest, BorrowWholeAfterFieldMove)
{
    // Borrowing the whole struct after a field move includes the moved field.
    expectError("struct Inner { pub v: i32 } struct S { pub a: Inner, pub b: Inner } fn main() {"
                " let mut p = S { a: Inner{v:1}, b: Inner{v:2} };"
                " let v = p.b; let r = &p; ret 0; }",
        "cannot borrow moved value");
}

// ── reference-typed method receivers (regression) ──────────────────────────────
// `m.add(5)` with `m: &mut S` must pass m's VALUE (the referent pointer), not
// `&m` (the address of the reference slot). Sema-only tests guard compilation;
// the runtime behaviour is locked in by Examples/method_ref.lis.

TEST_F(BorrowCheckerTest, MethodCallThroughMutRefReceiver)
{
    expectOk("struct S { pub v: i32 } impl S { fn add(self: &mut S, d: i32) { self.v = self.v + d; } }"
             " fn main() { let mut c = S { v: 1 }; let m = &mut c; m.add(4); ret 0; }");
}

TEST_F(BorrowCheckerTest, MethodCallThroughSharedRefReceiver)
{
    expectOk("struct S { pub v: i32 } impl S { fn get(self: &S) -> i32 { ret self.v; } }"
             " fn main() { let c = S { v: 7 }; let r = &c; let x = r.get(); ret 0; }");
}

TEST_F(BorrowCheckerTest, MethodCallMutRefAsSharedReceiver)
{
    expectOk("struct S { pub v: i32 } impl S { fn get(self: &S) -> i32 { ret self.v; } }"
             " fn main() { let mut c = S { v: 7 }; let m = &mut c; let x = m.get(); ret 0; }");
}

// ── C: shadowing / single-name rule ────────────────────────────────────────────

TEST_F(BorrowCheckerTest, VariableShadowingRejected)
{
    expectError("fn main() { let x = 1; let x = 2; }", "already exists");
}

TEST_F(BorrowCheckerTest, ShadowingInInnerBlockRejected)
{
    expectError("fn main() { let x = 1; { let x = 2; } }", "already exists");
}

TEST_F(BorrowCheckerTest, ShadowingParamRejected)
{
    expectError("fn f(x: i32) -> i32 { let x = 5; ret x; } fn main() { ret f(1); }",
        "already exists");
}

TEST_F(BorrowCheckerTest, DistinctNamesInBlocksOk)
{
    expectOk("fn main() { let x = 1; { let y = 2; } ret 0; }");
}

// ── C: move semantics ──────────────────────────────────────────────────────────

TEST_F(BorrowCheckerTest, UseAfterMoveRejected)
{
    expectError("struct S { pub v: i32 } fn main() { let x = S { v: 1 }; let y = x; let z = x.v; }",
        "moved");
}

TEST_F(BorrowCheckerTest, MoveThenReinitRejected)
{
    // Re-initialising a moved variable is rejected (single-owner, no revival).
    expectError("struct S { pub v: i32 } fn main() { let mut x = S { v: 1 }; let y = x;"
                " x = S { v: 2 }; ret x.v; }",
        "moved");
}

TEST_F(BorrowCheckerTest, MoveWholeAfterFieldMoveAllowed)
{
    // Moving one field then moving the whole value is allowed (the whole move
    // just carries the remaining fields; the partial-move bookkeeping permits it).
    expectOk("struct S { pub v: i32, pub w: i32 } fn main() { let x = S { v: 1, w: 2 };"
             " let a = x.v; let b = x; ret b.w; }");
}

TEST_F(BorrowCheckerTest, MoveFieldThenReinitFieldOk)
{
    expectOk("struct S { pub v: i32, pub w: i32 } fn main() { let mut x = S { v: 1, w: 2 };"
             " let a = x.v; x.v = 9; let b = x.w; ret a + b; }");
}

TEST_F(BorrowCheckerTest, MoveDisjointFieldsOk)
{
    expectOk("struct S { pub v: i32, pub w: i32 } fn main() { let x = S { v: 1, w: 2 };"
             " let a = x.v; let b = x.w; ret a + b; }");
}

TEST_F(BorrowCheckerTest, DoubleMoveRejected)
{
    expectError("struct S { pub v: i32 } fn main() { let x = S { v: 1 };"
                " let a = x; let b = x; }",
        "moved");
}

TEST_F(BorrowCheckerTest, CopyPrimitivesDoNotMove)
{
    expectOk("fn main() { let a = 5; let b = a; let c = a; ret b + c; }");
}

TEST_F(BorrowCheckerTest, CopyCharDoesNotMove)
{
    expectOk("fn main() { let a = 'x'; let b = a; let c = a; ret 0; }");
}

TEST_F(BorrowCheckerTest, CopyBoolDoesNotMove)
{
    expectOk("fn main() { let a = true; let b = a; let c = a; ret 0; }");
}

TEST_F(BorrowCheckerTest, NonCopyStructMoveForbidsSecondUse)
{
    expectError("struct S { pub v: i32 } fn main() { let x = S { v: 1 }; let a = x;"
                " let b = x; }",
        "moved");
}

// ── C: deeper paths and mixed projections ──────────────────────────────────────

TEST_F(BorrowCheckerTest, DeepNestedDisjointFields)
{
    expectOk("struct A { pub x: i32 } struct B { pub a: A, pub b: A } fn main() {"
             " let v = B { a: A { x: 1 }, b: A { x: 2 } };"
             " let p = &v.a.x; let q = &v.b.x; ret 0; }");
}

TEST_F(BorrowCheckerTest, DeepNestedAncestorDescendantReadOk)
{
    // Reading a field of the borrowed ancestor after a descendant borrow is fine
    // (no conflict — the ancestor borrow is still readable).
    expectOk("struct A { pub x: i32 } struct B { pub a: A } fn main() {"
             " let v = B { a: A { x: 1 } }; let p = &v.a; let q = &v.a.x; let t = p.x; }");
}

TEST_F(BorrowCheckerTest, DeepNestedMutDisjoint)
{
    expectOk("struct A { pub x: i32 } struct B { pub a: A, pub b: A } fn main() {"
             " let mut v = B { a: A { x: 1 }, b: A { x: 2 } };"
             " let p = &mut v.a.x; let q = &mut v.b.x; ret 0; }");
}

// Arrays of non-Copy structs are rejected (locked semantics: array elements are
// Copy-only), so there is no `&a[i].field` path to test — covered by the
// ArrayOfNonCopyElementsRejected test instead.

// ── C: match arms ──────────────────────────────────────────────────────────────

TEST_F(BorrowCheckerTest, BorrowInMatchArmOk)
{
    expectOk("enum O<T> { Some(T), None } fn main() { let o = O::Some(5);"
             " match o { Some(v) => { let r = &v; ret 0; }, None => { ret 0; } } }");
}

TEST_F(BorrowCheckerTest, MutateScrutineeAfterMatchOk)
{
    // The match consumes `o` (owned) — rebinding the name afterwards is a new
    // declaration, which the single-name rule rejects; use a fresh name.
    expectOk("enum O<T> { Some(T), None } fn main() { let o = O::Some(5);"
             " match o { Some(v) => { let _t = v; }, None => { } }"
             " let p = O::Some(1); let _q = p; ret 0; }");
}

TEST_F(BorrowCheckerTest, BorrowBindingInArmOk)
{
    expectOk("enum O<T> { Some(T), None } fn main() { let o = O::Some(5);"
             " match o { Some(v) => { let r = &v; let t = r; ret 0; }, None => { ret 0; } } }");
}

// ── C: loops ───────────────────────────────────────────────────────────────────

TEST_F(BorrowCheckerTest, LoopMutBorrowDiesEachIteration)
{
    // A &mut borrow created and used within each iteration dies at the
    // iteration end, so reading x after the loop is fine.
    expectOk("fn main() { let mut x = 1; let mut i = 0; while i < 3 {"
             " let r = &mut x; let t = r; i = i + 1; } let y = x; ret y; }");
}

TEST_F(BorrowCheckerTest, FreshBorrowEachIterationOk)
{
    expectOk("fn main() { let mut x = 1; let mut i = 0; while i < 3 {"
             " let r = &x; let t = r; i = i + 1; } ret 0; }");
}

TEST_F(BorrowCheckerTest, MutBorrowThenReadAfterLoop)
{
    expectOk("fn main() { let mut x = 5; let mut i = 0; while i < 2 {"
             " let r = &x; let _t = r; i = i + 1; } let y = x; ret y; }");
}

// ── C: if / else branches ──────────────────────────────────────────────────────

TEST_F(BorrowCheckerTest, BorrowInBothIfBranchesOk)
{
    expectOk("fn main() { let x = 5; let b = true; if b { let r = &x; let _t = r; }"
             " else { let r = &x; let _t = r; } ret 0; }");
}

TEST_F(BorrowCheckerTest, MutBorrowInThenEndsAtBranch)
{
    expectOk("struct S { pub v: i32 } fn main() { let mut p = S { v: 5 }; let b = true;"
             " if b { let r = &mut p; r.v = 9; } let y = p.v; ret y; }");
}

TEST_F(BorrowCheckerTest, BorrowsInBothBranchesIndependent)
{
    // A borrow created in one branch is scoped to that branch; both branches can
    // borrow the same value without conflict.
    expectOk("fn main() { let x = 5; let b = true; if b { let r = &x; let t = r; }"
             " else { let r = &x; let t = r; } let y = x; ret y; }");
}

// ── C: reborrow chains ─────────────────────────────────────────────────────────

TEST_F(BorrowCheckerTest, ReborrowViaRefBinding)
{
    // `let s = &r` reborrows the binding r (root = r); a chain of such bindings
    // copies the reference and is legal.
    expectOk("struct S { pub v: i32 } fn main() { let mut p = S { v: 1 };"
             " let r = &mut p; let s = &r; let u = s; ret 0; }");
}

TEST_F(BorrowCheckerTest, ReborrowChainSharedBinding)
{
    expectOk("struct S { pub v: i32 } fn main() { let p = S { v: 1 };"
             " let r = &p; let s = &r; let t = &s; let u = t; ret 0; }");
}

// ── C: write-through rules (locked semantics) ──────────────────────────────────

TEST_F(BorrowCheckerTest, WriteThroughSharedRefToFieldRejected)
{
    expectError("struct S { pub v: i32 } fn main() { let x = S { v: 1 }; let r = &x;"
                " r.v = 5; }",
        "immutable");
}

TEST_F(BorrowCheckerTest, WriteThroughMutRefToFieldAllowed)
{
    expectOk("struct S { pub v: i32 } fn main() { let mut x = S { v: 1 }; let r = &mut x;"
             " r.v = 5; let t = r.v; ret t; }");
}

TEST_F(BorrowCheckerTest, WriteThroughMutRefToArrayIndexAllowed)
{
    expectOk("fn main() { let mut a = [1, 2, 3]; let r = &mut a; r[1] = 9; let t = r[1]; ret t; }");
}

TEST_F(BorrowCheckerTest, WriteThroughSharedRefToArrayIndexRejected)
{
    // Indexing through a shared array reference is read-only.
    expectError("fn main() { let a = [1, 2, 3]; let r = &a; r[1] = 9; }",
        "cannot assign through a shared reference");
}

TEST_F(BorrowCheckerTest, WriteThroughMutRefToNestedFieldAllowed)
{
    expectOk("struct S { pub v: i32 } struct W { pub s: S } fn main() { let mut w = W { s: S { v: 1 } };"
             " let r = &mut w; r.s.v = 9; let t = r.s.v; ret t; }");
}

TEST_F(BorrowCheckerTest, AssignThroughSharedRefWholeRejected)
{
    expectError("struct S { pub v: i32 } fn main() { let x = S { v: 1 }; let r = &x;"
                " r = &x; }",
        "immutable");
}

// ── C: NLL across calls and expressions ────────────────────────────────────────

TEST_F(BorrowCheckerTest, BorrowDiesBeforeCallOk)
{
    expectOk("fn id(x: i32) -> i32 { ret x; } fn main() { let mut x = 5;"
             " { let r = &x; let t = r; } let y = id(x); ret y; }");
}

// ── C: array element borrows ───────────────────────────────────────────────────

TEST_F(BorrowCheckerTest, ArrayElementSharedBorrowOk)
{
    expectOk("fn main() { let a = [1, 2, 3]; let r = &a[1]; let t = r; ret 0; }");
}

TEST_F(BorrowCheckerTest, ArrayElementMutBorrowsOfDisjointIndicesOk)
{
    // A CONSTANT index is part of the place now (`a[0]` vs `a[1]`), so two
    // element borrows of different elements are disjoint and may both be live.
    // Every index used to collapse to the wildcard `[*]`, which made these
    // conflict even though they cannot alias (Rust accepts this too).
    expectOk("fn main() { let mut a = [1, 2, 3]; let r0 = &mut a[0]; let r1 = &mut a[1];"
             " let t0 = r0; let t1 = r1; ret 0; }");
}

TEST_F(BorrowCheckerTest, ArrayDynamicIndexStaysConservative)
{
    // An index the compiler cannot evaluate keeps the wildcard: it may be ANY
    // element, so it still conflicts with a borrow of a known one.
    expectError("fn main() { let mut a = [1, 2, 3]; let i = 1; let r0 = &mut a[0]; let r1 = &mut a[i];"
                " let t0 = r0; let t1 = r1; ret 0; }",
        "borrowed as mutable");
}

TEST_F(BorrowCheckerTest, WholeArrayMutBorrowBlocksAnyElement)
{
    expectError("fn main() { let mut a = [1, 2, 3]; let r = &mut a; let q = &mut a[1]; let t = r; }",
        "borrowed as mutable");
}

// ── deref-derived borrows: the alias table ─────────────────────────────────────
// `*r` (with `r = &mut x`) IS the place `x`, and `&mut *r` is a REBORROW of it.
// Before place resolution a borrow taken through a dereference registered
// nothing at all: two `&mut *r` on the same reference were accepted while both
// wrote through (Rust rejects the second with E0499).

TEST_F(BorrowCheckerTest, ReborrowThroughDerefIsAllowed)
{
    expectOk("fn main() { let mut x = 1; let r = &mut x; let s = &mut *r; *s = 5; ret x; }");
}

TEST_F(BorrowCheckerTest, WriteThroughOwnDerefIsAllowed)
{
    // Writing through your own exclusive borrow is what having one is for.
    expectOk("fn main() { let mut x = 1; let r = &mut x; *r = 9; ret x; }");
}

TEST_F(BorrowCheckerTest, SecondReborrowWhileTheFirstIsLiveRejected)
{
    expectError("fn main() { let mut x = 1; let r = &mut x; let s = &mut *r; let t = &mut *r;"
                " *s = 5; *t = 6; ret x; }",
        "borrowed as mutable");
}

TEST_F(BorrowCheckerTest, ReborrowEndsAtTheLastUseOfItsHolder)
{
    // NLL applies to a reborrow like to any promoted borrow: after `*s = 5` the
    // reborrow is dead, so reading the referent through r is fine again.
    expectOk("fn main() { let mut x = 1; let r = &mut x; let s = &mut *r; *s = 5; let v = *r; ret v; }");
}

TEST_F(BorrowCheckerTest, ReadThroughDerefWhileTheReborrowIsLiveRejected)
{
    // Reading `*r` USES r, and r is frozen while the reborrow lives.
    expectError("fn main() { let mut x = 1; let r = &mut x; let s = &mut *r; let v = *r; *s = v; ret x; }",
        "borrowed");
}

TEST_F(BorrowCheckerTest, DerefResolvesToTheOriginalPlace)
{
    // The reference is resolved through the alias table, not treated as an opaque
    // key: a borrow of `x` itself conflicts with a reborrow through `r`.
    expectError("fn main() { let mut x = 1; let r = &mut x; let s = &mut *r; let q = &mut x;"
                " *s = 5; let t = q; ret 0; }",
        "already borrowed");
}

TEST_F(BorrowCheckerTest, ArraySameElementMutBorrowConflict)
{
    expectError("fn main() { let mut a = [1, 2, 3]; let r0 = &mut a[0]; let r1 = &mut a[0];"
                " let t = r0; }",
        "borrowed as mutable");
}

TEST_F(BorrowCheckerTest, ArrayIndexBorrowAndMutateConflict)
{
    expectError("fn main() { let mut a = [1, 2, 3]; let r = &a[0]; a[0] = 9; let t = r; }",
        "borrowed");
}

TEST_F(BorrowCheckerTest, ArrayOfNonCopyElementsRejected)
{
    expectError("struct S { pub v: i32 } fn main() -> i32 { let a = [S { v: 1 }]; ret 0; }",
        "must be Copy");
}

// ── C: method receivers ────────────────────────────────────────────────────────

TEST_F(BorrowCheckerTest, MutReceiverBorrowEndsAfterCall)
{
    // The &mut receiver borrow dies after the method call, so a later shared
    // borrow of the same value is legal.
    expectOk("struct S { pub v: i32 } impl S { fn add(self: &mut S) { self.v = self.v + 1; } }"
             " fn main() { let mut c = S { v: 1 }; let m = &mut c; m.add(); let r = &c; ret 0; }");
}

TEST_F(BorrowCheckerTest, MethodCallEndsReceiverBorrow)
{
    expectOk("struct S { pub v: i32 } impl S { fn get(self: &S) -> i32 { ret self.v; } }"
             " fn main() { let c = S { v: 1 }; let r = &c; let x = r.get(); ret x; }");
}

TEST_F(BorrowCheckerTest, SelfMutWriteAllowed)
{
    expectOk("struct S { pub v: i32 } impl S { fn set(self: &mut S, d: i32) { self.v = d; } }"
             " fn main() { let mut c = S { v: 1 }; c.set(9); ret 0; }");
}

TEST_F(BorrowCheckerTest, SelfSharedWriteRejected)
{
    expectError("struct S { pub v: i32 } impl S { fn bad(self: &S) { self.v = 9; } }"
                " fn main() { let c = S { v: 1 }; c.bad(); ret 0; }",
        "immutable");
}

TEST_F(BorrowCheckerTest, BorrowDoesNotBlockWriteToOtherVar)
{
    // A borrow of x does not block writes to an unrelated variable.
    expectOk("fn main() { let mut x = 5; let mut y = 1; let r = &x; y = 9; let t = r; ret 0; }");
}

// ── C: misc safety ─────────────────────────────────────────────────────────────

TEST_F(BorrowCheckerTest, BorrowOfGlobalOk)
{
    expectOk("let g = 5; fn main() { let r = &g; let t = r; ret 0; }");
}

TEST_F(BorrowCheckerTest, MutateGlobalWhileBorrowedRejected)
{
    // Writing a global while it is borrowed is blocked. Globals use `let g` (no
    // `mut` keyword at global scope).
    expectError("let g = 5; fn main() { let r = &g; g = 6; let t = r; ret 0; }", "borrowed");
}

TEST_F(BorrowCheckerTest, NestedStructInitFieldBorrowOk)
{
    // Reading a field through a reference to a nested struct.
    expectOk("struct A { pub x: i32 } struct B { pub a: A } fn main() { let v = B { a: A { x: 1 } };"
             " let r = &v.a; let t = r.x; ret t; }");
}

TEST_F(BorrowCheckerTest, BorrowAfterFinalUseOfMovedSiblingOk)
{
    // Move one field, then borrow a disjoint field (the moved one is done).
    expectOk("struct S { pub v: i32, pub w: i32 } fn main() { let x = S { v: 1, w: 2 };"
             " let a = x.v; let r = &x.w; let t = r; ret a; }");
}

// ── C2: more NLL last-use edges ────────────────────────────────────────────────

TEST_F(BorrowCheckerTest, NllMutBorrowEndsBeforeFieldRead)
{
    // &mut borrow used, then a field read through a fresh path — no conflict.
    expectOk("struct S { pub v: i32 } fn main() { let mut x = S { v: 1 };"
             " let r = &mut x; let t = r.v; let u = x.v; ret t + u; }");
}

TEST_F(BorrowCheckerTest, NllSharedBorrowEndsAtCopy)
{
    expectOk("fn main() { let x = 5; let r = &x; let a = r; let b = x; }");
}

TEST_F(BorrowCheckerTest, NllMutBorrowReborrowedDies)
{
    expectOk("struct S { pub v: i32 } fn main() { let mut x = S { v: 1 };"
             " { let r = &mut x; let s = &r; let t = s; } let u = x.v; ret u; }");
}

TEST_F(BorrowCheckerTest, NllBorrowInExpressionDies)
{
    expectOk("fn main() { let mut x = 5; { let r = &x; let t = r; } x = 6; ret x; }");
}

TEST_F(BorrowCheckerTest, NllMutBorrowThenWholeReassign)
{
    expectOk("struct S { pub v: i32 } fn main() { let mut x = S { v: 1 };"
             " { let r = &mut x; let t = r.v; } x = S { v: 2 }; ret x.v; }");
}

TEST_F(BorrowCheckerTest, BorrowDiesBeforeReturn)
{
    expectOk("struct S { pub v: i32 } fn main() -> i32 { let x = S { v: 7 };"
             " let r = &x; let t = r.v; ret t; }");
}

TEST_F(BorrowCheckerTest, MutBorrowThenReturnValue)
{
    expectOk("struct S { pub v: i32 } fn main() -> i32 { let mut x = S { v: 3 };"
             " let r = &mut x; let t = r.v; ret t; }");
}

// ── C2: field-path read/write through refs ─────────────────────────────────────

TEST_F(BorrowCheckerTest, ReadNestedFieldThroughRef)
{
    expectOk("struct A { pub x: i32 } struct B { pub a: A } fn main() { let v = B { a: A { x: 5 } };"
             " let r = &v; let t = r.a.x; ret t; }");
}

TEST_F(BorrowCheckerTest, WriteNestedFieldThroughMutRef)
{
    expectOk("struct A { pub x: i32 } struct B { pub a: A } fn main() { let mut v = B { a: A { x: 1 } };"
             " let r = &mut v; r.a.x = 9; let t = r.a.x; ret t; }");
}

TEST_F(BorrowCheckerTest, ReadFieldThenMutBorrowSibling)
{
    expectOk("struct S { pub v: i32, pub w: i32 } fn main() { let mut x = S { v: 1, w: 2 };"
             " let a = x.v; let r = &mut x.w; let t = r; ret a; }");
}

TEST_F(BorrowCheckerTest, MutBorrowFieldThenReadSibling)
{
    expectOk("struct S { pub v: i32, pub w: i32 } fn main() { let mut x = S { v: 1, w: 2 };"
             " let r = &mut x.v; let t = x.w; let u = r; ret t; }");
}

TEST_F(BorrowCheckerTest, MutBorrowWholeThenFieldConflict)
{
    // &mut x (whole) then &x.v (field) — field is inside the whole borrow.
    expectError("struct S { pub v: i32 } fn main() { let mut x = S { v: 1 };"
                " let r = &mut x; let q = &x.v; let t = r.v; }",
        "borrowed");
}

TEST_F(BorrowCheckerTest, SharedBorrowWholeThenMutFieldConflict)
{
    expectError("struct S { pub v: i32 } fn main() { let x = S { v: 1 };"
                " let r = &x; let q = &mut x.v; let t = r.v; }",
        "borrowed");
}

TEST_F(BorrowCheckerTest, DeepDisjointMutThreeLevels)
{
    expectOk("struct A { pub x: i32, pub y: i32 } struct B { pub a: A, pub b: A } fn main() {"
             " let mut v = B { a: A { x: 1, y: 2 }, b: A { x: 3, y: 4 } };"
             " let r = &mut v.a.x; let s = &mut v.b.y; let t = &mut v.a.y; ret 0; }");
}

// ── C2: borrowing params and locals ────────────────────────────────────────────

TEST_F(BorrowCheckerTest, BorrowParamField)
{
    expectOk("struct S { pub v: i32 } fn f(s: &S) -> i32 { let r = s; let t = r.v; ret t; }"
             " fn main() { let x = S { v: 1 }; ret f(&x); }");
}

TEST_F(BorrowCheckerTest, MutBorrowParamField)
{
    expectOk("struct S { pub v: i32 } fn f(s: &mut S) { let r = s; r.v = 5; }"
             " fn main() { let mut x = S { v: 1 }; f(&mut x); ret 0; }");
}

TEST_F(BorrowCheckerTest, ReborrowParamAsLocal)
{
    expectOk("struct S { pub v: i32 } fn f(s: &S) -> i32 { let r = &s; let t = r; ret 0; }"
             " fn main() { let x = S { v: 1 }; ret f(&x); }");
}

TEST_F(BorrowCheckerTest, BorrowOfStructLiteralField)
{
    expectOk("struct S { pub v: i32 } fn main() { let r = &(S { v: 1 }); let t = r.v; ret t; }");
}

TEST_F(BorrowCheckerTest, BorrowTempResultOfCall)
{
    expectOk("fn make() -> i32 { ret 5; } fn main() { let r = &make(); let t = r; ret 0; }");
}

TEST_F(BorrowCheckerTest, ParamBorrowLifetimeIndependent)
{
    expectOk("struct S { pub v: i32 } fn f(s: &S) -> i32 { ret s.v; }"
             " fn main() { let a = S { v: 1 }; let b = S { v: 2 };"
             " let x = f(&a); let y = f(&b); ret x + y; }");
}

// ── C2: arrays and refs ────────────────────────────────────────────────────────

TEST_F(BorrowCheckerTest, ArrayWholeRefThenMutateOtherVar)
{
    expectOk("fn main() { let a = [1, 2, 3]; let mut b = 0; let r = &a; b = 9; let t = r; ret 0; }");
}

TEST_F(BorrowCheckerTest, ArraySharedThenMutArrayConflict)
{
    expectError("fn main() { let mut a = [1, 2, 3]; let r = &a; let q = &mut a; let t = r; }",
        "borrowed");
}

TEST_F(BorrowCheckerTest, ArrayMutThenSharedConflict)
{
    expectError("fn main() { let mut a = [1, 2, 3]; let r = &mut a; let q = &a; let t = r; }",
        "borrowed as mutable");
}

TEST_F(BorrowCheckerTest, ArrayElementSharedThenWholeMutConflict)
{
    // `&a[0]` borrows the array root, so a whole-array &mut conflicts.
    expectError("fn main() { let mut a = [1, 2, 3]; let r = &a[0]; let q = &mut a; let t = r; }",
        "borrowed");
}

TEST_F(BorrowCheckerTest, ArrayTwoSharedElementBorrowsOk)
{
    expectOk("fn main() { let a = [1, 2, 3]; let r0 = &a[0]; let r1 = &a[1]; let t = r0; ret 0; }");
}

TEST_F(BorrowCheckerTest, ArrayRefReadElementThroughIndex)
{
    expectOk("fn main() { let a = [4, 5, 6]; let r = &a; let t = r[2]; ret t; }");
}

// ── C2: if/else and moves ──────────────────────────────────────────────────────

TEST_F(BorrowCheckerTest, GenericParamUsedTwiceByValue)
{
    // DECISION: a generic parameter is subject to the ownership
    // rules like any other value. The arithmetic traits take their operands BY
    // VALUE, so `x + x` consumes x twice unless the parameter is Copy-bound
    // (rustc reports E0382 for the same code). The HIR checker is lenient here —
    // its generic-operator path does no move bookkeeping — which is exactly the
    // gap the MIR port closes.
    // The trait is declared locally: this harness has no stdlib search path, so
    // `impt math { ... }` cannot be resolved here.
    const char *src = "trait Add { fn add(self, other: Self) -> Self; }"
                      " fn f<T: Add>(x: T) -> T { ret x + x; }"
                      " fn main() -> i32 { ret 0; }";
    // Both implementations reject THIS shape (the HIR checker does bookkeep a
    // user-declared operator trait's operands); the difference was specific to
    // the stdlib's seeded marker traits, see the three RuntimeTest cases that now
    // write `T: Numeric + Copy`.
    expectError(src, "use of moved value");
}

TEST_F(BorrowCheckerTest, MoveInOneBranchDoesNotPoisonTheOther)
{
    // DECISION: moves are tracked as CFG DATAFLOW, so a move in one
    // branch does not poison the other — the branches are exclusive at runtime
    // (Rust accepts this too). The HIR checker walks the tree in source order
    // with ONE global moved-state per binding, so the then-branch's move leaked
    // into the else-branch and this was rejected as "use of moved value": that
    // rejection was an artifact of the approximation, not a language rule.
    expectOk("struct S { pub v: i32 } fn main() { let x = S { v: 1 }; let b = true;"
             " if b { let y = x; ret 0; } else { let t = x.v; ret t; } }");
}

TEST_F(BorrowCheckerTest, MoveInBranchThenUseAfterRejected)
{
    // A move in the then-branch consumes x on that path; using x after the if
    // is unsound if the branch was taken.
    expectError("struct S { pub v: i32 } fn main() { let x = S { v: 1 }; let b = true;"
                " if b { let y = x; } let t = x.v; }",
        "moved");
}

TEST_F(BorrowCheckerTest, BorrowInThenMoveInElse)
{
    expectError("struct S { pub v: i32 } fn main() { let x = S { v: 1 }; let b = true;"
                " if b { let r = &x; let t = r; } else { let y = x; }"
                " let u = x; }",
        "moved");
}

TEST_F(BorrowCheckerTest, MutBorrowInBothBranchesIndependent)
{
    expectOk("struct S { pub v: i32 } fn main() { let mut x = S { v: 1 }; let b = true;"
             " if b { let r = &mut x; r.v = 2; } else { let r = &mut x; r.v = 3; }"
             " let t = x.v; ret t; }");
}

// NOTE: `let r;` (uninitialized) is not supported in this language, so a borrow
// "merged from both branches into an outer binding" is not expressible — each
// branch's borrows are scoped to the branch. No test for it.

// ── C2: misc safety ────────────────────────────────────────────────────────────

TEST_F(BorrowCheckerTest, CopyDoesNotMoveStruct)
{
    // Structs are NOT Copy — a second use is a move, rejected.
    expectError("struct S { pub v: i32 } fn main() { let x = S { v: 1 };"
                " let a = x; let b = x; }",
        "moved");
}

TEST_F(BorrowCheckerTest, CloneViaCopyPrimitive)
{
    expectOk("fn main() { let a = 5; let b = a; let c = a; let d = b + c; ret d; }");
}

TEST_F(BorrowCheckerTest, BorrowAfterCopyPrimitive)
{
    expectOk("fn main() { let a = 5; let b = a; let r = &a; let t = r; ret b; }");
}

TEST_F(BorrowCheckerTest, MutBorrowThenPrimitiveCopy)
{
    expectOk("fn main() { let mut a = 5; let r = &mut a; let t = r; let b = a; ret 0; }");
}

TEST_F(BorrowCheckerTest, BorrowChainThroughFunctionArg)
{
    expectOk("fn take(s: &S) -> i32 { ret s.v; } struct S { pub v: i32 }"
             " fn main() { let x = S { v: 7 }; let r = &x; let t = take(r); ret t; }");
}

TEST_F(BorrowCheckerTest, ReassignBorrowedVarConflict)
{
    expectError("fn main() { let mut x = 5; let r = &x; x = 6; let t = r; }", "borrowed");
}

TEST_F(BorrowCheckerTest, UnusedMutBorrowDoesNotBlockRead)
{
    expectOk("fn main() { let mut x = 5; let r = &mut x; let t = x; ret t; }");
}

TEST_F(BorrowCheckerTest, MutBorrowThenMoveOtherVar)
{
    expectOk("struct S { pub v: i32 } fn main() { let mut x = S { v: 1 }; let y = S { v: 2 };"
             " let r = &mut x; let z = y; ret 0; }");
}

TEST_F(BorrowCheckerTest, TwoStructsIndependentBorrows)
{
    expectOk("struct S { pub v: i32 } fn main() { let mut a = S { v: 1 }; let mut b = S { v: 2 };"
             " let r = &mut a; let s = &mut b; ret 0; }");
}

TEST_F(BorrowCheckerTest, BorrowWholeThenUseFieldAfterDeath)
{
    expectOk("struct S { pub v: i32 } fn main() { let x = S { v: 1 };"
             " { let r = &x; let t = r.v; } let u = x.v; ret u; }");
}

// NOTE: field access through a REF-TO-REF (`&&S`) is not supported — the member
// access checker rejects "member access on non-struct type '&S'". A ref-to-ref
// can only be copied (`let s = &r; let u = s;`), which the reborrow tests cover.

TEST_F(BorrowCheckerTest, ParamBorrowWriteThroughMut)
{
    expectOk("struct S { pub v: i32 } fn f(s: &mut S) { s.v = 9; }"
             " fn main() { let mut x = S { v: 1 }; f(&mut x); ret x.v; }");
}

TEST_F(BorrowCheckerTest, ParamSharedWriteRejected)
{
    expectError("struct S { pub v: i32 } fn f(s: &S) { s.v = 9; }"
                " fn main() { let x = S { v: 1 }; f(&x); ret 0; }",
        "immutable");
}

TEST_F(BorrowCheckerTest, BorrowLocalRefToCopy)
{
    expectOk("fn main() { let x = 5; let r = &x; let s = r; ret 0; }");
}

TEST_F(BorrowCheckerTest, MutBorrowThenReadDifferentField)
{
    expectOk("struct S { pub v: i32, pub w: i32 } fn main() { let mut x = S { v: 1, w: 2 };"
             " let r = &mut x.v; let t = x.w; let u = r; ret t; }");
}

// ── C3: NLL & lifetimes ────────────────────────────────────────────────────────

TEST_F(BorrowCheckerTest, NllMutBorrowScopedBlock)
{
    expectOk("struct S { pub v: i32 } fn main() { let mut x = S { v: 1 };"
             " { let r = &mut x; r.v = 2; } let t = x.v; ret t; }");
}

TEST_F(BorrowCheckerTest, BorrowEndsAtFunctionEnd)
{
    expectOk("struct S { pub v: i32 } fn f() -> i32 { let x = S { v: 3 }; let r = &x; ret r.v; }"
             " fn main() { ret f(); }");
}

TEST_F(BorrowCheckerTest, MutBorrowTempInStatement)
{
    expectOk("struct S { pub v: i32 } fn main() { let mut x = S { v: 1 };"
             " { let r = &mut x; r.v = 5; } let t = x.v; ret t; }");
}

// ── C3: field paths deeper ─────────────────────────────────────────────────────

TEST_F(BorrowCheckerTest, ThreeLevelMutFieldDisjoint)
{
    expectOk("struct A { pub x: i32, pub y: i32 } struct B { pub a: A, pub b: A } struct C { pub b: B }"
             " fn main() { let mut c = C { b: B { a: A { x: 1, y: 2 }, b: A { x: 3, y: 4 } } };"
             " let r = &mut c.b.a.x; let s = &mut c.b.b.y; ret 0; }");
}

TEST_F(BorrowCheckerTest, TwoLevelSamePathConflict)
{
    expectError("struct A { pub x: i32 } struct B { pub a: A } fn main() { let mut v = B { a: A { x: 1 } };"
                " let r = &mut v.a; let s = &mut v.a.x; let t = r.x; }",
        "borrowed");
}

TEST_F(BorrowCheckerTest, FieldBorrowThenWholeMoveAfterLastUse)
{
    // A FIELD borrow is a borrow of (a part of) x, and it ends at the holder's
    // last use like any other (same decision as MoveWhileDeadBorrowAllowed).
    expectOk("struct S { pub v: i32 } fn main() { let x = S { v: 1 };"
             " let r = &x.v; let y = x; }");
}

TEST_F(BorrowCheckerTest, FieldMoveThenOtherFieldBorrow)
{
    expectOk("struct S { pub v: i32, pub w: i32 } fn main() { let x = S { v: 1, w: 2 };"
             " let a = x.v; let r = &x.w; ret a; }");
}

TEST_F(BorrowCheckerTest, NestedStructMutFieldWrite)
{
    expectOk("struct A { pub x: i32 } struct B { pub a: A } fn main() { let mut b = B { a: A { x: 1 } };"
             " let r = &mut b.a; r.x = 9; let t = b.a.x; ret t; }");
}

// ── C3: method receivers & calls ───────────────────────────────────────────────

TEST_F(BorrowCheckerTest, MethodSharedReceiverDoesNotMove)
{
    expectOk("struct S { pub v: i32 } impl S { fn get(self: &S) -> i32 { ret self.v; } }"
             " fn main() { let c = S { v: 1 }; let a = c.get(); let b = c.v; ret a + b; }");
}

TEST_F(BorrowCheckerTest, MethodMutReceiverMove)
{
    // &mut self receiver borrows; after the call the value is usable again.
    expectOk("struct S { pub v: i32 } impl S { fn bump(self: &mut S) { self.v = self.v + 1; } }"
             " fn main() { let mut c = S { v: 1 }; c.bump(); let t = c.v; ret t; }");
}

TEST_F(BorrowCheckerTest, MethodChainedOnValue)
{
    expectOk("struct S { pub v: i32 } impl S { fn add(self: &mut S, d: i32) { self.v = self.v + d; }"
             " fn get(self: &S) -> i32 { ret self.v; } }"
             " fn main() { let mut c = S { v: 1 }; c.add(5); let t = c.get(); ret t; }");
}

TEST_F(BorrowCheckerTest, MethodOnMutRefReceiver)
{
    expectOk("struct S { pub v: i32 } impl S { fn add(self: &mut S, d: i32) { self.v = self.v + d; } }"
             " fn main() { let mut c = S { v: 1 }; let m = &mut c; m.add(4);"
             " let t = c.v; ret t; }");
}

// ── C3: moves & copies ─────────────────────────────────────────────────────────

TEST_F(BorrowCheckerTest, MoveParamIntoLocal)
{
    expectOk("struct S { pub v: i32 } fn f(x: S) -> i32 { let y = x; ret y.v; }"
             " fn main() { let a = S { v: 5 }; ret f(a); }");
}

TEST_F(BorrowCheckerTest, MoveReturnValue)
{
    expectOk("struct S { pub v: i32 } fn make() -> S { ret S { v: 3 }; }"
             " fn main() { let x = make(); ret x.v; }");
}

TEST_F(BorrowCheckerTest, MoveWholeThenBorrowSibling)
{
    expectError("struct S { pub v: i32, pub w: i32 } fn main() { let x = S { v: 1, w: 2 };"
                " let y = x; let r = &x.w; }",
        "moved");
}

TEST_F(BorrowCheckerTest, CopyFieldThenMutateWhole)
{
    expectOk("struct S { pub v: i32 } fn main() { let mut x = S { v: 1 };"
             " let a = x.v; x.v = 9; ret a; }");
}

TEST_F(BorrowCheckerTest, MoveInLoopBodyRejectedSecondIteration)
{
    expectError("struct S { pub v: i32 } fn main() { let x = S { v: 1 }; let mut i = 0;"
                " while i < 2 { let y = x; i = i + 1; } }",
        "moved");
}

// ── C3: arrays & refs ──────────────────────────────────────────────────────────

TEST_F(BorrowCheckerTest, ArrayBorrowThenReadElement)
{
    expectOk("fn main() { let a = [1, 2, 3]; let r = &a; let t = r[0]; ret t; }");
}

TEST_F(BorrowCheckerTest, ArrayElementBorrowThenWholeRead)
{
    expectOk("fn main() { let a = [1, 2, 3]; let r = &a[0]; let t = a[1]; ret t; }");
}

TEST_F(BorrowCheckerTest, ArrayMutBorrowThenElementRead)
{
    expectOk("fn main() { let mut a = [1, 2, 3]; let r = &mut a; let t = r[1]; ret t; }");
}

TEST_F(BorrowCheckerTest, ArrayIndexExpressionBorrow)
{
    expectOk("fn main() { let a = [1, 2, 3]; let i = 1; let r = &a[i]; let t = r; ret 0; }");
}

// ── C3: globals ────────────────────────────────────────────────────────────────

TEST_F(BorrowCheckerTest, GlobalBorrowThenUse)
{
    expectOk("let g = 5; fn main() { let r = &g; let t = r; let u = g; ret 0; }");
}

TEST_F(BorrowCheckerTest, GlobalMutBorrowConflict)
{
    expectError("let g = 5; fn main() { let r = &g; let s = &mut g; let t = r; }", "borrowed");
}

TEST_F(BorrowCheckerTest, GlobalInFunctionBorrow)
{
    // Borrow a global inside a function, then read it directly.
    expectOk("let g = 3; fn f() -> i32 { let r = &g; let t = g; ret t; }"
             " fn main() { ret f(); }");
}

// ── C3: misc ───────────────────────────────────────────────────────────────────

TEST_F(BorrowCheckerTest, MultipleBorrowsOfDifferentVars)
{
    expectOk("fn main() { let mut a = 1; let mut b = 2; let mut c = 3;"
             " let r1 = &mut a; let r2 = &mut b; let r3 = &mut c; ret 0; }");
}

TEST_F(BorrowCheckerTest, BorrowReassignInLoop)
{
    expectOk("fn main() { let mut x = 5; let mut i = 0; while i < 3 {"
             " let r = &x; let t = r; i = i + 1; } ret 0; }");
}

TEST_F(BorrowCheckerTest, BorrowAfterTempScope)
{
    expectOk("struct S { pub v: i32 } fn main() { let mut x = S { v: 1 };"
             " { let r = &x; let t = r.v; } let y = x.v; ret y; }");
}

TEST_F(BorrowCheckerTest, MutBorrowTwoFieldsSequential)
{
    expectOk("struct S { pub v: i32, pub w: i32 } fn main() { let mut x = S { v: 1, w: 2 };"
             " { let r = &mut x.v; let t = r; } { let r = &mut x.w; let t = r; } ret 0; }");
}

TEST_F(BorrowCheckerTest, SharedBorrowDoesNotBlockRead)
{
    expectOk("fn main() { let x = 5; let r = &x; let t = x; ret t; }");
}

TEST_F(BorrowCheckerTest, MutBorrowWriteThroughFieldOnly)
{
    expectOk("struct S { pub v: i32 } fn main() { let mut x = S { v: 1 };"
             " let r = &mut x; r.v = 7; ret r.v; }");
}

TEST_F(BorrowCheckerTest, BorrowOfScalarViaCopy)
{
    expectOk("fn main() { let x = 5; let r = &x; let s = r; let t = s; ret 0; }");
}

TEST_F(BorrowCheckerTest, ReborrowSharedKeepsAlive)
{
    expectError("fn main() { let mut x = 5; let r = &x; let s = &r; let t = &mut x; let u = r; }",
        "borrowed");
}

TEST_F(BorrowCheckerTest, TwoLevelStructBorrowDisjoint)
{
    expectOk("struct A { pub x: i32 } struct B { pub a: A, pub b: A } fn main() { let mut v = B { a: A { x: 1 }, b: A { x: 2 } };"
             " let r = &mut v.a; let s = &mut v.b; ret 0; }");
}

TEST_F(BorrowCheckerTest, BorrowAfterMoveOfSiblingField)
{
    expectOk("struct S { pub v: i32, pub w: i32 } fn main() { let x = S { v: 1, w: 2 };"
             " let a = x.v; let r = &x.w; let t = r; ret a; }");
}

// ── C4: final borrow breadth ───────────────────────────────────────────────────

TEST_F(BorrowCheckerTest, BorrowWholeThenMutateFieldAfterDeath)
{
    expectOk("struct S { pub v: i32 } fn main() { let mut x = S { v: 1 };"
             " { let r = &x; let t = r.v; } x.v = 9; ret 0; }");
}

TEST_F(BorrowCheckerTest, TwoSequentialMutBorrows)
{
    expectOk("fn main() { let mut x = 5; { let r = &mut x; let t = r; }"
             " { let r = &mut x; let t = r; } ret 0; }");
}

TEST_F(BorrowCheckerTest, SharedBorrowAcrossTwoReads)
{
    expectOk("struct S { pub v: i32, pub w: i32 } fn main() { let x = S { v: 1, w: 2 };"
             " let r = &x; let a = r.v; let b = r.w; ret a + b; }");
}

TEST_F(BorrowCheckerTest, MutBorrowFieldThenWholeRead)
{
    expectOk("struct S { pub v: i32, pub w: i32 } fn main() { let mut x = S { v: 1, w: 2 };"
             " let r = &mut x.v; let t = x.w; let u = r; ret t; }");
}

TEST_F(BorrowCheckerTest, BorrowParamAndLocal)
{
    expectOk("struct S { pub v: i32 } fn f(s: &S, x: i32) -> i32 { let r = s; let t = r.v; ret t + x; }"
             " fn main() { let s = S { v: 3 }; ret f(&s, 2); }");
}

TEST_F(BorrowCheckerTest, NestedStructMutBorrow)
{
    expectOk("struct A { pub x: i32 } struct B { pub a: A } fn main() { let mut b = B { a: A { x: 1 } };"
             " let r = &mut b.a; r.x = 5; ret 0; }");
}

TEST_F(BorrowCheckerTest, ArrayMutThenElementReadOk)
{
    expectOk("fn main() { let mut a = [1, 2, 3]; { let r = &mut a; let t = r[0]; }"
             " let u = a[1]; ret 0; }");
}

TEST_F(BorrowCheckerTest, GlobalMutatedAfterBorrowDeath)
{
    expectOk("let g = 5; fn main() { { let r = &g; let t = r; } g = 6; let u = g; ret 0; }");
}

TEST_F(BorrowCheckerTest, MoveThenReborrowNewVar)
{
    expectOk("struct S { pub v: i32 } fn main() { let x = S { v: 1 }; let y = x;"
             " let r = &y; let t = r.v; ret t; }");
}

TEST_F(BorrowCheckerTest, BorrowOfTwoDifferentParams)
{
    expectOk("struct S { pub v: i32 } fn f(a: &S, b: &S) -> i32 { ret a.v + b.v; }"
             " fn main() { let x = S { v: 1 }; let y = S { v: 2 }; ret f(&x, &y); }");
}

TEST_F(BorrowCheckerTest, FieldBorrowInLoopEachIteration)
{
    expectOk("struct S { pub v: i32 } fn main() { let mut x = S { v: 1 }; let mut i = 0;"
             " while i < 3 { let r = &x.v; let t = r; i = i + 1; } ret 0; }");
}

TEST_F(BorrowCheckerTest, MutBorrowEndsBeforeLoop)
{
    expectOk("fn main() { let mut x = 5; { let r = &mut x; let t = r; }"
             " let mut i = 0; while i < 3 { let u = x; i = i + 1; } ret 0; }");
}

TEST_F(BorrowCheckerTest, ReborrowOfParamMut)
{
    expectOk("struct S { pub v: i32 } fn f(s: &mut S) { let r = s; r.v = 9; }"
             " fn main() { let mut x = S { v: 1 }; f(&mut x); ret 0; }");
}

TEST_F(BorrowCheckerTest, CopyStructFieldTwice)
{
    expectOk("struct S { pub v: i32, pub w: i32 } fn main() { let x = S { v: 1, w: 2 };"
             " let a = x.v; let b = x.v; ret a + b; }");
}

TEST_F(BorrowCheckerTest, MutBorrowWholeThenFieldWriteConflict)
{
    expectError("struct S { pub v: i32 } fn main() { let mut x = S { v: 1 };"
                " let r = &mut x; x.v = 5; let t = r.v; }",
        "borrowed");
}

TEST_F(BorrowCheckerTest, SharedBorrowWholeThenWholeWrite)
{
    expectError("struct S { pub v: i32 } fn main() { let mut x = S { v: 1 };"
                " let r = &x; x = S { v: 2 }; let t = r.v; }",
        "borrowed");
}

TEST_F(BorrowCheckerTest, NestedBorrowDoesNotConflictWithSibling)
{
    expectOk("struct A { pub x: i32 } struct B { pub a: A, pub b: i32 } fn main() {"
             " let mut v = B { a: A { x: 1 }, b: 2 }; let r = &mut v.a.x; let s = &mut v.b; ret 0; }");
}

TEST_F(BorrowCheckerTest, TempBorrowOfLiteral)
{
    expectOk("fn main() { let r = &5; let t = r; ret 0; }");
}

TEST_F(BorrowCheckerTest, MutBorrowOfArrayElementThenOtherElement)
{
    // Distinct CONSTANT indices are disjoint places: the second
    // borrow no longer conflicts. Writing through the first element while the
    // second is borrowed is likewise fine.
    expectOk("fn main() { let mut a = [1, 2, 3]; let r0 = &mut a[0]; let r1 = &mut a[1];"
             " *r0 = 7; *r1 = 8; let t = r0; *t = 9; ret 0; }");
}

TEST_F(BorrowCheckerTest, ParamMoveThenUseOther)
{
    expectOk("struct S { pub v: i32 } fn f(x: S, y: S) -> i32 { let a = x; let b = y; ret a.v + b.v; }"
             " fn main() { let p = S { v: 1 }; let q = S { v: 2 }; ret f(p, q); }");
}

TEST_F(BorrowCheckerTest, BorrowSiblingAfterFieldWrite)
{
    expectOk("struct S { pub v: i32, pub w: i32 } fn main() { let mut x = S { v: 1, w: 2 };"
             " x.v = 9; let r = &x.w; let t = r; let u = x.w; ret u; }");
}

TEST_F(BorrowCheckerTest, GlobalScalarBorrow)
{
    expectOk("let g = 7; fn main() { let r = &g; let t = g; ret t; }");
}

TEST_F(BorrowCheckerTest, MutBorrowScopedToIfBody)
{
    expectOk("struct S { pub v: i32 } fn main() { let mut x = S { v: 1 };"
             " if true { let r = &mut x; r.v = 2; } let t = x.v; ret t; }");
}

TEST_F(BorrowCheckerTest, CopyThenBorrowCopy)
{
    expectOk("fn main() { let x = 5; let y = x; let r = &x; let t = r; ret y; }");
}

TEST_F(BorrowCheckerTest, TwoFieldBorrowsConflict)
{
    expectError("struct S { pub v: i32 } fn main() { let mut x = S { v: 1 };"
                " let r = &mut x.v; let s = &mut x.v; let t = r; }",
        "borrowed");
}

TEST_F(BorrowCheckerTest, MoveThenUseMovedFieldRejected)
{
    expectError("struct S { pub v: i32 } fn main() { let x = S { v: 1 }; let y = x;"
                " let z = x.v; }",
        "moved");
}

TEST_F(BorrowCheckerTest, BorrowParamMutThenRead)
{
    expectOk("struct S { pub v: i32 } fn f(s: &mut S) -> i32 { let r = s; let t = r.v; ret t; }"
             " fn main() { let mut x = S { v: 4 }; ret f(&mut x); }");
}

// ── `&mut T` is NOT Copy (exclusivity) + implicit reborrow ─────────────────────
// A shared `&T` may be duplicated freely, but a mutable `&mut T` may not: two
// live copies of an exclusive reference would both claim unique access to the
// referent. Forwarding one to another function still works — the callee receives
// a REBORROW whose borrow ends when the call returns, so the binding stays
// usable. That is the same temporary borrow a method receiver already creates.

TEST_F(BorrowCheckerTest, MutRefIsNotCopy)
{
    expectError("struct S { pub v: i32 } fn main() { let mut x = S { v: 1 }; let a = &mut x;"
                " let b = a; let c = a; }",
        "use of moved value");
}

TEST_F(BorrowCheckerTest, SharedRefIsStillCopy)
{
    expectOk("struct S { pub v: i32 } fn main() { let x = S { v: 1 }; let a = &x;"
             " let b = a; let c = a; ret c.v; }");
}

TEST_F(BorrowCheckerTest, MutRefReborrowOnCallKeepsTheBindingUsable)
{
    expectOk("struct S { pub v: i32 } fn g(p: &mut S) { p.v = 2; }"
             " fn f(p: &mut S) { g(p); g(p); }"
             " fn main() { let mut x = S { v: 1 }; f(&mut x); ret x.v; }");
}

TEST_F(BorrowCheckerTest, MutRefReborrowOnChainedReceiverCalls)
{
    // The receiver path reborrows too, so a `&mut` receiver binding can serve
    // several calls instead of being consumed by the first one.
    expectOk("struct S { pub v: i32 } impl S { fn bump(self: &mut S) { self.v = self.v + 1; } }"
             " fn f(s: &mut S) { s.bump(); s.bump(); }"
             " fn main() { let mut x = S { v: 1 }; f(&mut x); ret x.v; }");
}

TEST_F(BorrowCheckerTest, MutRefBindingNeedsAnInitializer)
{
    // Non-Copy bindings must be initialized where they are declared; a bare
    // `let r: &mut S;` would be an un-owned, unusable binding.
    expectError("struct S { pub v: i32 } fn main() { let r: &mut S; ret 0; }",
        "without an initializer");
}

// ── two-phase borrows (reservations) ──────────────────────────────────────────
// A &mut receiver / reference argument is only RESERVED while the rest of the
// call is still being evaluated, so a SIBLING argument may still read the very
// same place: s.set(s.n + 5) is legal. Before this rule every such call had to
// hoist the value into a temporary (the lisvm project did that at 30+ sites).
// Writes and moves are NOT relaxed: the callee may observe the place through
// the reservation afterwards.

TEST_F(BorrowCheckerTest, TwoPhaseReceiverAllowsReadingSiblingArg)
{
    expectOk("struct S { pub n: i32 }"
             " impl S { fn set(self: &mut S, v: i32) { self.n = v; } }"
             " fn main() { let mut s = S { n: 1 }; s.set(s.n + 5); ret 0; }");
}

TEST_F(BorrowCheckerTest, TwoPhaseReceiverAllowsReadingSiblingIndexArg)
{
    // The lisvm shape: code.patch(jz, code.count).
    expectOk("struct C { pub ops: [i32; 4], pub count: i32 }"
             " impl C { fn patch(self: &mut C, i: i32, v: i32) { self.ops[i] = v; } }"
             " fn main() { let mut c = C { ops: [0, 0, 0, 0], count: 1 }; c.patch(0, c.count); ret 0; }");
}

TEST_F(BorrowCheckerTest, TwoPhaseMutArgAllowsReadingSiblingArg)
{
    // The other lisvm shape: vm_push(self, self.vars[arg]) — a free function
    // whose &mut parameter is fed from a method body.
    expectOk("struct S { pub n: i32, pub m: i32 }"
             " fn bump(x: &mut S, v: i32) { x.n = v; }"
             " fn f(s: &mut S) { bump(s, s.m + 1); }"
             " fn main() { let mut x = S { n: 0, m: 1 }; f(&mut x); ret 0; }");
}

TEST_F(BorrowCheckerTest, TwoPhaseReservationStillBlocksAMove)
{
    // Passing the reserved place BY VALUE consumes it: the callee would hold a
    // second owner of a value that the reservation still refers to.
    expectError("struct S { pub a: [i32; 2] }"
                " impl S { fn take(self: &mut S, other: S) { self.a[0] = other.a[1]; } }"
                " fn main() { let mut s = S { a: [1, 2] }; s.take(s); ret 0; }",
        "because it is borrowed");
}

TEST_F(BorrowCheckerTest, NestedCallReborrowsDoNotOverlap)
{
    // DECISION: the two reborrows of `*s` do NOT overlap. MIR runs
    // the inner call first ('_r = call a(copy s); call b(copy s, _r);'), so a's
    // exclusive borrow is released before b's is taken — the machine never holds
    // two &mut to the same place. The HIR checker sees ONE source statement and
    // treats b's argument reservation as live across it, which is the same
    // statement-granularity conservatism as WriteAfterTheReservationReturned-
    // Allowed. (Two reborrows in a single CALL — f(s, s) — are still rejected:
    // there the reservations really do overlap.)
    expectOk("struct S { pub n: i32 }"
             " fn a(x: &mut S) -> i32 { ret x.n; }"
             " fn b(x: &mut S, v: i32) { x.n = v; }"
             " fn f(s: &mut S) { b(s, a(s)); }"
             " fn main() { let mut x = S { n: 0 }; f(&mut x); ret 0; }");
}

TEST_F(BorrowCheckerTest, WriteAfterTheReservationReturnedAllowed)
{
    // DECISION: the reservation ends when the CALL returns. MIR has
    // linearized the source statement into '_t = &mut *s; _r = call take(_t);
    // s.n = _r;', so the write happens after the callee released the borrow —
    // nothing aliases at that point (rustc accepts this shape too).
    expectOk("struct S { pub n: i32 }"
             " fn take(x: &mut S) -> i32 { ret x.n; }"
             " fn f(s: &mut S) { s.n = take(s); }"
             " fn main() { let mut x = S { n: 0 }; f(&mut x); ret 0; }");
}
