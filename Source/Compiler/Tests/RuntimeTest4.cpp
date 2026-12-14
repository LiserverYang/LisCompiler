// Split out of RuntimeTest.cpp: the fixture and the helpers live in
// RuntimeTestFixture.hpp, and each runtime test TU compiles in PARALLEL
// (see TestModule.py). Keep new tests in whichever file fits; the split is
// purely about compile time.

#include "RuntimeTestFixture.hpp"

// ── P4 regression: cast narrowing must use explicit bit widths ─────────────────
// The old check compared PrimKind enum ordinals, silently depending on the enum
// being declared in width order. These pin the widths explicitly.

TEST_F(RuntimeTest, CastI64ToI32NarrowingRejected)
{
    expectCompileFail("fn f(x: i64) -> i32 { ret x as i32; } fn main() -> i32 { ret f(1); }",
        "smaller integer type");
}

TEST_F(RuntimeTest, CastI8ToI64WideningAllowed)
{
    // i8 → i64 is a widening cast. Literals are i32, so build the i8 input via
    // char → i8 (the language's byte path, as string.lis does). NOTE: `'\\0'`
    // in the C++ string is the two chars backslash-zero (a NUL char literal in
    // .lis) — a bare `'\0'` would embed an actual NUL byte into the source.
    expectRun("fn f(x: i8) -> i64 { ret x as i64; }"
              " fn main() -> i64 { let a = 'A' as i8; let b = '\\0' as i8; ret f(a) + f(b); }",
        65);
}

TEST_F(RuntimeTest, CastI8ToCharAllowed)
{
    // Byte read back as char (the cast the heap buffer's element reads use).
    expectRun("fn main() -> i32 { let x = 'x' as i8; let c = x as char; ret c as i32; }", 120);
}

TEST_F(RuntimeTest, SharedRefReceiverReadsThrough)
{
    expectRun("struct counter { pub value: i32 } impl counter {"
              " fn new(v: i32) -> counter { ret counter { value: v }; }"
              " fn get(self: &counter) -> i32 { ret self.value; } }"
              " fn main() -> i32 { let c = counter::new(7); let r = &c; ret r.get(); }",
        7);
}

TEST_F(RuntimeTest, PartialMoveDropNoDoubleFree)
{
    // Borrow field a, move sibling b, scope-end drop must not double-free.
    expectRun("struct Inner { pub v: i32 } impl Drop for Inner { fn drop(self) {} }"
              " struct Pair { pub a: Inner, pub b: Inner }"
              " fn main() -> i32 { let mut p = Pair { a: Inner{v:1}, b: Inner{v:2} };"
              " let r = &p.a; let v = p.b; let w = r.v; ret w; }",
        1);
}

TEST_F(RuntimeTest, GenericStructStaticMethodOwnGenerics)
{
    expectRun("struct box<T> { pub v: T } impl box { fn new<T>(_v: T) { ret box { v: _v }; } }"
              " fn main() -> i32 { let b = box::new(10); ret b.v; }",
        10);
}

// ── match / enum runtime ──────────────────────────────────────────────────────

TEST_F(RuntimeTest, EnumMatchUnitVariant)
{
    expectRun("enum color { red, green, blue } fn main() -> i32 {"
              " let c = color::green;"
              " match c { red => { ret 1; }, green => { ret 2; }, blue => { ret 3; }, }"
              " }",
        2);
}

TEST_F(RuntimeTest, EnumMatchUnitVariantWildcard)
{
    expectRun("enum flag { on, off } fn main() -> i32 {"
              " let o = flag::off;"
              " match o { on => { ret 1; }, _ => { ret 0; }, }"
              " }",
        0);
}

TEST_F(RuntimeTest, EnumMatchExpression)
{
    // `let y = match ...` — a value match with tail expressions.
    expectRunWithPrologue("enum Option<T> { Some(T), None } fn main() -> i32 {"
                          " let o = Option::Some(7);"
                          " let y = match o { Some(v) => v + 1, None => 0 };"
                          " ret y; }",
        "",
        8);
}

TEST_F(RuntimeTest, PrintStringAndChar)
{
    expectOutput("fn main() -> i32 { print(\"hi\"); print('!'); println(); ret 0; }",
        "hi!\n",
        0);
}

TEST_F(RuntimeTest, MathAbsClamp)
{
    expectRun("fn main() -> i32 { ret abs(0 - 5) + clamp(12, 0, 10); }", 15);
}

// ── operator type-check / Numeric constraint (soundness) ───────────────────────

TEST_F(RuntimeTest, GenericMaxOnStructRejected)
{
    // `max<T: Numeric>` with a struct arg must be rejected at the call site,
    // NOT crash LLVM on an invalid ICmp.
    expectCompileFail("struct box { pub a: i32, pub b: i32 }"
                      " fn main() -> i32 { max(box{a:1,b:2}, box{a:3,b:4}); ret 0; }",
        "Numeric");
}

TEST_F(RuntimeTest, GenericOperatorFunctionStruct)
{
    // A generic `fn sum<T: Add>` monomorphized over a struct implementing Add.
    expectRunWithPrologue("struct Vec2 { pub x: i32, pub y: i32 }"
                          " impl Add for Vec2 { fn add(self, other: Self) -> Vec2 {"
                          "   ret Vec2 { x: self.x + other.x, y: self.y + other.y }; } }"
                          " fn sum<T: Add>(a: T, b: T) -> T { ret a + b; }"
                          " fn main() -> i32 { let v = sum(Vec2{x:1,y:2}, Vec2{x:3,y:4});"
                          " ret v.x + v.y; }",
        kMathPrologue,
        10);
}

// ── stdlib breadth (option / math / char / iterator helpers) ───────────────────

TEST_F(RuntimeTest, OptionHelpers)
{
    // A bare `Option::None` can't infer T in a generic-arg position, so the
    // test builds a concrete none via a local helper (return-position inference).
    expectRun("fn mk_none() -> Option<i32> { ret Option::None; }"
              " fn main() -> i32 {"
              " let a = Option::Some(7);"
              " let x = unwrap_or(a, 0); let y = unwrap_or(mk_none(), 0);"
              " ret x + y; }",
        7);
}

TEST_F(RuntimeTest, IteratorLastNthProduct)
{
    expectRun("fn main() -> i32 {"
              " let last_ = unwrap_or(last(range(1, 5)), 0);"    // 4
              " let nth_ = unwrap_or(nth(range(10, 20), 3), 0);" // 13
              " let prod = product(range(1, 5));"                // 24
              " ret last_ + nth_ + prod; }",
        4 + 13 + 24);
}

TEST_F(RuntimeTest, ArrayElementWrite)
{
    expectRun("fn main() -> i32 { let mut a = [1, 2, 3]; a[1] = 9; ret a[1]; }", 9);
}

TEST_F(RuntimeTest, ArrayOfCharsAndLoop)
{
    expectRun("fn main() -> i32 { let mut a = [1, 2, 3, 4]; let mut s = 0;"
              " let mut i = 0; while i < 4 { s = s + a[i]; i = i + 1; }"
              " a[3] = 40; ret s + a[3]; }",
        50);
}

TEST_F(RuntimeTest, StringIsEmpty)
{
    // is_empty() flips from true (String::new) to false after a push_char.
    expectRun("fn main() -> i32 { let mut s = String::new();"
              " let mut e = 0;"
              " if s.is_empty() { e = e + 1; }"
              " s.push_char('a');"
              " if s.is_empty() { ret e; } else { ret e + 1; }"
              " }",
        2);
}

// The heap primitives ARE the compiler's unsafe core: they take raw pointers and
// lower straight to libc malloc/free/memcpy/strlen with no bounds, lifetime or
// aliasing checking. They are therefore callable only from the standard library,
// which is what makes the rest of the language's heap use auditable. The heap
// path itself is covered end-to-end by the String tests (alloc/grow/free).
TEST_F(RuntimeTest, HeapPrimitivesAreStdlibOnly)
{
    expectCompileFail("fn main() -> i32 { let p = __alloc(8); ret 0; }",
        "can only be called from the standard library");
    expectCompileFail("fn main() -> i32 { let p = __alloc(8); __free(p); ret 0; }",
        "can only be called from the standard library");
    expectCompileFail("fn f(p: *i8) -> i32 { ret __strlen(p); } fn main() -> i32 { ret 0; }",
        "can only be called from the standard library");
}

TEST_F(RuntimeTest, PrivateFieldCannotBeConstructedOutsideItsType)
{
    expectCompileFail("struct S { v: i32 } fn main() -> i32 { let s = S { v: 1 }; ret 0; }",
        "field 'v' of 'S' is private");
}

TEST_F(RuntimeTest, PrivateFieldIsInaccessibleFromAFreeFunction)
{
    expectCompileFail("struct S { v: i32 } fn peek(s: &S) -> i32 { ret s.v; }"
                      " fn main() -> i32 { ret 0; }",
        "field 'v' of 'S' is private");
}

TEST_F(RuntimeTest, StringFieldsArePrivateButAccessorsWork)
{
    expectCompileFail("fn main() -> i32 { let s = String::from_lit(\"ab\"); ret s.len; }",
        "field 'len' of 'String' is private");
    expectRun("fn main() -> i32 { let s = String::from_lit(\"ab\"); ret s.len(); }", 2);
}

// B4: explicit `[T; 0]` is not a legal type.
TEST_F(RuntimeTest, ZeroSizeArrayTypeRejected)
{
    expectCompileFail("fn main() -> i32 { let a: [i32; 0] = [1]; ret 0; }",
        "array size must be a positive integer");
}

// C1: global initializers must be literals — else they'd silently zero-initialize.
TEST_F(RuntimeTest, GlobalArrayInitializerRejected)
{
    expectCompileFail("let g = [1, 2]; fn main() -> i32 { ret 0; }",
        "global variable initializer must be a literal");
}

// E5: builtin / libc names are reserved.
TEST_F(RuntimeTest, ReservedBuiltinNameRejected)
{
    expectCompileFail("fn __alloc(n: i32) -> i32 { ret 0; } fn main() -> i32 { ret 0; }",
        "reserved by the compiler");
}

// D1 (runtime): an out-of-bounds array index aborts the process.
TEST_F(RuntimeTest, ArrayOobAborts)
{
    ASSERT_TRUE(compile("fn main() -> i32 { let a = [1, 2, 3]; ret a[99]; }"))
        << "compilation failed";
    int code = linkAndRun();
    EXPECT_NE(code, 0) << "out-of-bounds array index must abort, got exit 0";
}

// A1: push_char grows exactly when the null terminator would overflow.
TEST_F(RuntimeTest, StringPushCharGrowsAtCap)
{
    expectRun("fn main() -> i32 { let mut s = String::new();"
              " let mut i = 0; while i < 16 { s.push_char('a'); i = i + 1; }"
              " ret s.len(); }",
        16);
}

// 2. #[i_know] statement attribute: relaxes the integer-narrowing cast ERROR
//    to a warning (data may still truncate — the user takes responsibility).
TEST_F(RuntimeTest, IKnowAttributeAllowsNarrowingCast)
{
    expectRun("fn main() -> i32 { let big: i64 = 1 as i64;"
              " #[i_know = \"i know what I'm doing\"] let t: i32 = big as i32;"
              " ret t; }",
        1);
}

TEST_F(RuntimeTest, ForInsideIfBodyExecutes)
{
    expectRun("fn main() -> i32 { let mut r = 0;"
              " if true { for x in range(1, 3) { r = r + x; } } ret r; }",
        3);
}

TEST_F(RuntimeTest, ElseIfElseBranchRuns)
{
    // The final `else` of an else-if chain must also be reachable.
    expectRun("fn main() -> i32 { let x = 50; let mut r = 0;"
              " if x < 5 { r = 1; } else if x < 20 { r = 2; } else { r = 3; }"
              " ret r; }",
        3);
}

TEST_F(RuntimeTest, IfInsideForBodyRegression)
{
    // Direction check: for body containing an if already worked; must stay.
    expectRun("fn main() -> i32 { let mut r = 0;"
              " for x in range(1, 4) { if x > 1 { r = r + x; } } ret r; }",
        5);
}

TEST_F(RuntimeTest, BoolFalseCastToIntIsZero)
{
    expectRun("fn main() -> i32 { let b = false; ret b as i32; }", 0);
}

TEST_F(RuntimeTest, BoolCastResultInArithmetic)
{
    // The cast result must be a usable 1/0 value, not -1 (which would give 9).
    expectRun("fn main() -> i32 { let b = true; ret 10 + (b as i32); }", 11);
}

TEST_F(RuntimeTest, ArithmeticParenthesesOverridePrecedence)
{
    expectRun("fn main() -> i32 { ret (2 + 3) * 4; }", 20);
}

TEST_F(RuntimeTest, ArithmeticModuloNegativeIsCstyle)
{
    // The result of `%` follows the dividend (C semantics): -17 % 5 = -2.
    // Take the magnitude so the exit code stays positive.
    expectRun("fn main() -> i32 { let a = 0 - 17; let r = a % 5;"
              " if r < 0 { ret 0 - r; } ret r; }",
        2);
}

TEST_F(RuntimeTest, I16AdditionFits)
{
    expectRun("fn main() -> i32 { let a = 'A' as i16; let b = 'A' as i16;"
              " let c = a + b; ret c as i32; }",
        130);
}

TEST_F(RuntimeTest, I64Multiplication)
{
    expectRun("fn main() -> i64 { let a = 100 as i64; let b = 20 as i64;"
              " let c = a * b; ret c; }",
        2000);
}

TEST_F(RuntimeTest, I8BitwiseAnd)
{
    // 'A'=65 (0b1000001) & 'B'=66 (0b1000010) = 0b1000000 = 64.
    expectRun("fn main() -> i32 { let a = 'A' as i8; let b = 'B' as i8;"
              " let c = a & b; ret c as i32; }",
        64);
}

TEST_F(RuntimeTest, FloatComparison)
{
    expectRun("fn main() -> i32 { if 3.5 > 3.0 { ret 1; } ret 0; }", 1);
}

TEST_F(RuntimeTest, FloatModuloVariables)
{
    expectOutput("fn main() -> i32 { let x = 10.0; let y = 4.0; let z = x - y * 2.0;"
                 " print(z); println(); ret 0; }",
        "2.000000\n",
        0);
}

TEST_F(RuntimeTest, I8ToCharCast)
{
    expectRun("fn main() -> i32 { let a = 'A' as i8; let c = a as char; ret c as i32; }", 65);
}

TEST_F(RuntimeTest, CharToI64Widening)
{
    expectRun("fn main() -> i64 { let c = 'A'; ret c as i64; }", 65);
}

TEST_F(RuntimeTest, IntToBoolCastRejected)
{
    // bool is not an integer target → "integer can only be cast to float or integer".
    expectCompileFail("fn main() -> i32 { let x = 1 as bool; ret 0; }",
        "can only be cast to float or integer");
}

TEST_F(RuntimeTest, WhileEvenSumUpTo20)
{
    expectRun("fn main() -> i32 { let mut i = 0; let mut s = 0;"
              " while i < 20 { i = i + 1; if (i % 2) == 0 { s = s + i; } } ret s; }",
        110);
}

TEST_F(RuntimeTest, WhileBreakEarlyExitCode)
{
    expectRun("fn main() -> i32 { let mut i = 0; let mut s = 0;"
              " while i < 100 { i = i + 1; if i == 10 { break; } s = s + i; } ret s; }",
        45);
}

TEST_F(RuntimeTest, ForRangeSum1To10)
{
    expectRun("fn main() -> i32 { let mut s = 0; for x in range(1, 11) { s = s + x; } ret s; }", 55);
}

TEST_F(RuntimeTest, ForContinueSkipsThree)
{
    expectRun("fn main() -> i32 { let mut s = 0; for x in range(1, 6) {"
              " if x == 3 { continue; } s = s + x; } ret s; }",
        12);
}

// ── B: recursion ───────────────────────────────────────────────────────────────

TEST_F(RuntimeTest, RecursionFactorial)
{
    expectRun("fn fact(n: i32) -> i32 { if n <= 1 { ret 1; } ret n * fact(n - 1); }"
              " fn main() -> i32 { ret fact(5); }",
        120);
}

TEST_F(RuntimeTest, RecursionNestedDepth)
{
    // Count nesting depth via two mutually-independent recursive helpers.
    expectRun("fn down(n: i32) -> i32 { if n == 0 { ret 0; } ret 1 + down(n - 1); }"
              " fn main() -> i32 { ret down(3) + down(4); }",
        7);
}

TEST_F(RuntimeTest, FunctionPointerMoveSemantics)
{
    // A function reference is a value: `let b = a` MOVES it, leaving `a`
    // unusable (single-owner). Calling through the moved binding works.
    expectRun("fn dbl(x: i32) -> i32 { ret x * 2; } fn main() -> i32 { let a = dbl;"
              " let b = a; ret b(5); }",
        10);
}

TEST_F(RuntimeTest, BitOrAssociativity)
{
    // 1 | 2 = 3, 3 | 4 = 7.
    expectRun("fn main() -> i32 { ret 1 | 2 | 4; }", 7);
}

// ── `^` (XOR): the infix operator added ─────────────────────────────

TEST_F(RuntimeTest, XorBasic)
{
    expectRun("fn main() -> i32 { ret 6 ^ 3; }", 5);
}

TEST_F(RuntimeTest, XorAssociativity)
{
    // 6 ^ 3 = 5, 5 ^ 1 = 4.
    expectRun("fn main() -> i32 { ret 6 ^ 3 ^ 1; }", 4);
}

TEST_F(RuntimeTest, XorPrecedenceBetweenAndAndOr)
{
    // C/Rust precedence: `&` binds tighter than `^`, `^` tighter than `|`.
    // With the correct order: 3 & 1 = 1, 2 ^ 1 = 3, 1 | 3 = 3.
    // `^` looser than `|` would give (1|2) ^ (3&1) = 3 ^ 1 = 2; `^` tighter
    // than `&` would give 1 | ((2^3) & 1) = 1 | 1 = 1 — both distinguishable.
    expectRun("fn main() -> i32 { ret 1 | 2 ^ 3 & 1; }", 3);
}

TEST_F(RuntimeTest, XorSelfIsZero)
{
    expectRun("fn main() -> i32 { let x = 12345; ret x ^ x; }", 0);
}

TEST_F(RuntimeTest, XorOnBoolRejected)
{
    // Bitwise operators are integer-only (bool is not an Integer).
    expectCompileFail("fn main() -> i32 { let a = true; let b = false; let c = a ^ b; ret 0; }",
        "requires integer operands");
}

// ── Ord (marker) and Hash (method): the key protocols of the containers ───────
//
// NOTE on naming: these snippets keep their top-level names distinctive
// (hash_key_of, ord_probe_ok). A user top-level function whose name matches a
// LOCAL inside a stdlib module is reported as a shadowing conflict today
// (e.g. "param 'x' shadows a previous definition" out of math.lis) — a
// pre-existing wart of the no-shadowing rule, tracked separately.

TEST_F(RuntimeTest, HashTraitOnI32UsesTheBuiltinMixing)
{
    // A generic body cannot call a method on a primitive, so `k.hash()` with K
    // instantiated to i32 is lowered by monomorphization to the 32-bit
    // multiplicative mix `k * 2654435761` (silent wraparound does the mixing).
    // 7 * 2654435761 mod 2^32 = 1401181143 -> % 100 = 43.
    expectRun("fn hash_key_of<T: Hash>(key_arg: &T) -> i32 { ret key_arg.hash(); }"
              " fn main() -> i32 { let probe_key = 7; ret hash_key_of(&probe_key) % 100; }",
        43);
}

TEST_F(RuntimeTest, HashTraitOnStringIsFnv1a)
{
    // FNV-1a over the bytes: offset basis 2166136261, prime 16777619.
    // "abc" -> 0x1a47e90b = 440920331. Equal strings must hash equally.
    expectRun("fn hash_key_of<T: Hash>(key_arg: &T) -> i32 { ret key_arg.hash(); }"
              " fn main() -> i32 { let probe_a = String::from_lit(\"abc\");"
              " let probe_b = String::from_lit(\"abc\");"
              " if hash_key_of(&probe_a) != 440920331 { ret 1; }"
              " if hash_key_of(&probe_a) != hash_key_of(&probe_b) { ret 2; }"
              " ret 0; }",
        0);
}

TEST_F(RuntimeTest, HashTraitImplementedByUserStruct)
{
    // A struct key implements the trait by hand; the call inside the generic
    // body retargets to that method at monomorphization.
    expectRun("struct Key { pub a: i32 }"
              " impl Hash for Key { fn hash(self: &Key) -> i32 { ret self.a ^ 12345; } }"
              " fn hash_key_of<T: Hash>(key_arg: &T) -> i32 { ret key_arg.hash(); }"
              " fn main() -> i32 { let probe_k = Key { a: 7 }; ret hash_key_of(&probe_k); }",
        7 ^ 12345);
}

TEST_F(RuntimeTest, OrdMarkerTraitAcceptsPrimitivesAndOptedInStructs)
{
    // i32 is seeded with Ord; a struct opts in with an empty impl (+ a real
    // PartialOrd, which is what the ordered containers compare keys with).
    expectRun("struct K { pub v: i32 } impl Ord for K { }"
              " impl PartialOrd for K { fn lt(self: &Self, o: &Self) -> bool { ret self.v < o.v; }"
              "  fn gt(self: &Self, o: &Self) -> bool { ret self.v > o.v; }"
              "  fn le(self: &Self, o: &Self) -> bool { ret self.v <= o.v; }"
              "  fn ge(self: &Self, o: &Self) -> bool { ret self.v >= o.v; } }"
              " fn ord_probe_ok<T: Ord>(arg: &T) -> i32 { ret 5; }"
              " fn main() -> i32 { let probe_k = K { v: 1 }; let probe_n = 2;"
              " ret ord_probe_ok(&probe_k) + ord_probe_ok(&probe_n); }",
        10);
}

TEST_F(RuntimeTest, HashBoundRejectsUnsupportedKeyWidths)
{
    // Hash is seeded on i32 only: the primitive lowering multiplies by an i32
    // constant, so an i64 key is rejected by the bound (clearly, not silently).
    expectCompileFail("fn hash_key_of<T: Hash>(key_arg: &T) -> i32 { ret key_arg.hash(); }"
                      " fn main() -> i32 { let probe_big = 5 as i64; ret hash_key_of(&probe_big); }",
        "didn't implement the trait constraint");
}

TEST_F(RuntimeTest, SiblingCallInGenericStructLinks)
{
    // A method of a generic struct calling a SIBLING method receives 'self' of
    // the bare DEFINITION type, which reports no generic arguments. The call was
    // recorded without the struct's own parameters, so monomorphization skipped
    // the instantiation and the program compiled but failed to LINK
    // ("undefined reference to ...::helper"). expectRunProc is the path that
    // links — the in-process MCJIT path would not catch it.
    expectRunProc("struct Box<K: Ord + PartialOrd, V> { pub k: K, pub v: V, pub n: i32 }"
                  " impl Box { fn helper(self: &Box) -> i32 { ret self.n; }"
                  "             fn outer(self: &Box) -> i32 { ret self.helper() + 1; } }"
                  " fn main() -> i32 { let b = Box { k: 1, v: 2, n: 3 }; ret b.outer(); }",
        4);
}

TEST_F(RuntimeTest, OpOverloadBitXor)
{
    expectRun("struct M { pub x: i32 } impl BitXor for M { fn bitxor(self, o: Self) -> M {"
              " ret M { x: self.x ^ o.x }; } }"
              " fn main() -> i32 { let a = M { x: 6 }; let b = M { x: 3 }; let c = a ^ b; ret c.x; }",
        5);
}

// ── B: enums and match ─────────────────────────────────────────────────────────

TEST_F(RuntimeTest, EnumUnitDispatchValue)
{
    expectRun("enum E { A, B, C } fn main() -> i32 { let e = E::B;"
              " let y = match e { A => 1, B => 2, C => 3 }; ret y; }",
        2);
}

TEST_F(RuntimeTest, EnumValueArmNoBlock)
{
    expectRun("enum E { A, B } fn main() -> i32 { let e = E::A;"
              " let y = match e { A => 10, B => 20 }; ret y; }",
        10);
}

TEST_F(RuntimeTest, EnumWithPartialEqImpl)
{
    expectRun("enum E { A, B } impl PartialEq for E { fn eq(self: &Self, o: &Self) -> bool {"
              " ret true; } fn ne(self: &Self, o: &Self) -> bool { ret false; } }"
              " fn main() -> i32 { let e = E::A; if e == E::A { ret 1; } ret 0; }",
        1);
}

TEST_F(RuntimeTest, GlobalWrite)
{
    expectRun("let g = 1; fn main() -> i32 { g = g + 5; ret g; }", 6);
}

TEST_F(RuntimeTest, GlobalMutatedInFunction)
{
    expectRun("let g = 0; fn bump() { g = g + 1; } fn main() -> i32 {"
              " bump(); bump(); bump(); ret g; }",
        3);
}

// ── B: generics ────────────────────────────────────────────────────────────────

TEST_F(RuntimeTest, GenericIdentityFunction)
{
    expectRun("fn id<T>(x: T) -> T { ret x; } fn main() -> i32 { ret id(42); }", 42);
}

TEST_F(RuntimeTest, GenericStructMethod)
{
    expectRun("struct W<T> { pub v: T } impl W<T> { fn get(self) -> T { ret self.v; } }"
              " fn main() -> i32 { let w = W { v: 8 }; ret w.get(); }",
        8);
}

// ── B: arrays ──────────────────────────────────────────────────────────────────

TEST_F(RuntimeTest, ArrayBasicIndex)
{
    expectRun("fn main() -> i32 { let a = [1, 2, 3]; ret a[0] + a[2]; }", 4);
}

TEST_F(RuntimeTest, ArraySingleElement)
{
    expectRun("fn main() -> i32 { let a = [42]; ret a[0]; }", 42);
}

TEST_F(RuntimeTest, StringFromLiteral)
{
    expectRun("fn main() -> i32 { let s = String::from_lit(\"hi\"); ret s.len(); }", 2);
}

TEST_F(RuntimeTest, StringGrowPastCap)
{
    // 30 pushes forces multiple buffer reallocations (cap starts at 16).
    expectRun("fn main() -> i32 { let mut s = String::new(); let mut i = 0;"
              " while i < 30 { s.push_char('a'); i = i + 1; } ret s.len(); }",
        30);
}

TEST_F(RuntimeTest, StringPushStrThenIndex)
{
    expectRun("fn main() -> i32 { let mut s = String::from_lit(\"ab\");"
              " s.push_str(\"cde\"); match s.index(4) {"
              " Some(c) => { ret c as i32; }, None => { ret 0; } } }",
        101);
}

TEST_F(RuntimeTest, OpOverloadDivision)
{
    expectRun("struct V { pub x: i32 } impl Div for V { fn div(self, o: Self) -> V {"
              " ret V { x: self.x / o.x }; } } fn main() -> i32 {"
              " let a = V { x: 20 }; let b = V { x: 4 }; ret (a / b).x; }",
        5);
}

TEST_F(RuntimeTest, OpOverloadEqual)
{
    expectRun("struct V { pub x: i32 } impl PartialEq for V { fn eq(self: &Self, o: &Self) -> bool {"
              " ret self.x == o.x; } fn ne(self: &Self, o: &Self) -> bool { ret self.x != o.x; } }"
              " fn main() -> i32 { let a = V { x: 5 }; let b = V { x: 5 };"
              " if a == b { ret 1; } ret 0; }",
        1);
}

TEST_F(RuntimeTest, OptionIsSomeOnNone)
{
    // `Option::None` standalone can't infer T — pin it via a return-type helper.
    expectRun("fn none_i() -> Option<i32> { ret Option::None; }"
              " fn main() -> i32 { let o = none_i(); if is_some(o) { ret 1; } ret 0; }",
        0);
}

TEST_F(RuntimeTest, OptionUnwrapOrSome)
{
    expectRun("fn main() -> i32 { ret unwrap_or(Option::Some(7), 0); }", 7);
}

TEST_F(RuntimeTest, OptionAndSomeSome)
{
    // and(Some(1), Some(5)) → Some(5).
    expectRun("fn main() -> i32 { let a = and(Option::Some(1), Option::Some(5));"
              " match a { Some(v) => { ret v; }, None => { ret 0; } } }",
        5);
}

TEST_F(RuntimeTest, OptionFunctionsChain)
{
    expectRun("fn main() -> i32 { let o = Option::Some(3);"
              " let u = unwrap_or(o, 100); let s = is_some(Option::Some(u));"
              " if s { ret u; } ret 0; }",
        3);
}

TEST_F(RuntimeTest, MathMaxBasic)
{
    expectRun("fn main() -> i32 { ret max(3, 7); }", 7);
}

TEST_F(RuntimeTest, MathClampWithin)
{
    expectRun("fn main() -> i32 { ret clamp(5, 0, 10); }", 5);
}

TEST_F(RuntimeTest, MathAbsPositive)
{
    expectRun("fn main() -> i32 { ret abs(7); }", 7);
}

TEST_F(RuntimeTest, MathFabsNegative)
{
    expectOutput("fn main() -> i32 { print(fabs(0.0 - 3.5)); println(); ret 0; }",
        "3.500000\n",
        0);
}

TEST_F(RuntimeTest, MathGcdOneIsOne)
{
    expectRun("fn main() -> i32 { ret gcd(1, 100); }", 1);
}

TEST_F(RuntimeTest, MathLcmWithZero)
{
    expectRun("fn main() -> i32 { ret lcm(0, 5); }", 0);
}

TEST_F(RuntimeTest, MathIpowSmallBase)
{
    expectRun("fn main() -> i32 { ret ipow(3, 3); }", 27);
}

TEST_F(RuntimeTest, MathIsEvenNegative)
{
    expectRun("fn main() -> i32 { if is_even(0 - 4) { ret 1; } ret 0; }", 1);
}

TEST_F(RuntimeTest, MathSignPositive)
{
    expectRun("fn main() -> i32 { ret sign(5); }", 1);
}

TEST_F(RuntimeTest, MathSignZero)
{
    expectRun("fn main() -> i32 { ret sign(0); }", 0);
}

TEST_F(RuntimeTest, MathLerpStart)
{
    expectOutput("fn main() -> i32 { print(lerp(0.0, 10.0, 0.0)); println(); ret 0; }",
        "0.000000\n",
        0);
}

TEST_F(RuntimeTest, MathLerpBeyondRange)
{
    expectOutput("fn main() -> i32 { print(lerp(0.0, 10.0, 2.0)); println(); ret 0; }",
        "20.000000\n",
        0);
}

TEST_F(RuntimeTest, CharIsAlphaUpper)
{
    expectRun("fn main() -> i32 { if is_alpha('Z') { ret 1; } ret 0; }", 1);
}

TEST_F(RuntimeTest, CharIsAlphanumericPunct)
{
    expectRun("fn main() -> i32 { if is_alphanumeric('!') { ret 1; } ret 0; }", 0);
}

TEST_F(RuntimeTest, CharIsWhitespaceLetter)
{
    expectRun("fn main() -> i32 { if is_whitespace('a') { ret 1; } ret 0; }", 0);
}

// ── E: iterator.lis ────────────────────────────────────────────────────────────

TEST_F(RuntimeTest, IteratorRangeSum1To5)
{
    expectRun("fn main() -> i32 { ret sum(range(1, 5)); }", 10);
}

TEST_F(RuntimeTest, IteratorFirstSome)
{
    expectRun("fn main() -> i32 { let f = first(range(1, 5));"
              " match f { Some(v) => { ret v; }, None => { ret 0; } } }",
        1);
}

TEST_F(RuntimeTest, IteratorNthValid)
{
    expectRun("fn main() -> i32 { let n = nth(range(10, 20), 3);"
              " match n { Some(v) => { ret v; }, None => { ret 0; } } }",
        13);
}

TEST_F(RuntimeTest, IteratorProductEmpty)
{
    expectRun("fn main() -> i32 { ret product(range(3, 3)); }", 1);
}

TEST_F(RuntimeTest, ExampleGenericType)
{
    expectExample("generic_type", 0);
}

TEST_F(RuntimeTest, ExampleMatch)
{
    expectExample("match", 8);
}

TEST_F(RuntimeTest, ExampleOperator)
{
    expectExample("operator", 41);
}

TEST_F(RuntimeTest, ExamplePrint)
{
    expectExample("print", 0);
}

TEST_F(RuntimeTest, DropGenericType)
{
    expectRun("struct Box<T> { pub v: T } impl Drop for Box<i32> { fn drop(self) { } }"
              " fn main() -> i32 { let b = Box { v: 5 }; ret b.v; }",
        5);
}

TEST_F(RuntimeTest, DropFieldWithNestedDrop)
{
    expectRun("struct Inner { pub v: i32 } impl Drop for Inner { fn drop(self) { } }"
              " struct Outer { pub i: Inner, pub v: i32 } impl Drop for Outer { fn drop(self) { } }"
              " fn main() -> i32 { let o = Outer { i: Inner { v: 1 }, v: 2 }; ret o.v; }",
        2);
}

TEST_F(RuntimeTest, EnumMatchExpressionValue)
{
    expectRun("enum E { A, B } fn main() -> i32 { let e = E::B;"
              " ret match e { A => 1, B => 2 }; }",
        2);
}

TEST_F(RuntimeTest, EnumPayloadTupleMatch)
{
    expectRun("enum E { P(i32, i32), Q } fn main() -> i32 { let e = E::P(2, 3);"
              " match e { P(a, b) => { ret a * b; }, Q => { ret 0; } } }",
        6);
}

// ── B2: more strings ───────────────────────────────────────────────────────────

TEST_F(RuntimeTest, StringEmptyNewIndex)
{
    expectRun("fn main() -> i32 { let s = String::new();"
              " match s.index(0) { Some(c) => { ret 1; }, None => { ret 0; } } }",
        0);
}

TEST_F(RuntimeTest, StringDoubleAppend)
{
    expectRun("fn main() -> i32 { let mut s = String::new();"
              " s.push_str(\"ab\"); s.push_str(\"cd\"); ret s.len(); }",
        4);
}

TEST_F(RuntimeTest, StringNewThenPushStrThenIndex)
{
    expectRun("fn main() -> i32 { let mut s = String::new(); s.push_str(\"xyz\");"
              " match s.index(1) { Some(c) => { ret c as i32; }, None => { ret 0; } } }",
        121);
}

TEST_F(RuntimeTest, OpOverloadBitOr)
{
    expectRun("struct M { pub x: i32 } impl BitOr for M { fn bitor(self, o: Self) -> M {"
              " ret M { x: self.x | o.x }; } } fn main() -> i32 {"
              " let a = M { x: 6 }; let b = M { x: 3 }; ret (a | b).x; }",
        7);
}

TEST_F(RuntimeTest, OpOverloadMixedWithPrimitive)
{
    expectRun("struct V { pub x: i32 } impl Add for V { fn add(self, o: Self) -> V {"
              " ret V { x: self.x + o.x }; } } fn main() -> i32 {"
              " let a = V { x: 10 }; let b = V { x: 5 }; let v = a + b;"
              " ret v.x + 100; }",
        115);
}

TEST_F(RuntimeTest, I64ReturnFromCastChain)
{
    expectRun("fn main() -> i64 { let a = 'A' as i8; let b = a as i64; ret b; }", 65);
}

TEST_F(RuntimeTest, FloatCompareMixed)
{
    expectRun("fn main() -> i32 { if 2.5 < 3.5 && 3.5 < 4.5 { ret 1; } ret 0; }", 1);
}

TEST_F(RuntimeTest, GlobalModifiedInLoop)
{
    expectRun("let g = 0; fn main() -> i32 { let mut i = 0;"
              " while i < 5 { g = g + 1; i = i + 1; } ret g; }",
        5);
}

// ── B2: more generics ──────────────────────────────────────────────────────────

TEST_F(RuntimeTest, GenericSwapLikeViaStruct)
{
    expectRun("struct Pair<T> { pub a: T, pub b: T } fn main() -> i32 {"
              " let p = Pair { a: 1, b: 2 }; let q = Pair { a: p.b, b: p.a }; ret q.a; }",
        2);
}

TEST_F(RuntimeTest, WhileNestedContinue)
{
    expectRun("fn main() -> i32 { let mut i = 0; let mut s = 0;"
              " while i < 10 { i = i + 1; if (i % 3) == 0 { continue; } s = s + i; } ret s; }",
        37);
}

TEST_F(RuntimeTest, ForIteratingComputedRange)
{
    expectRun("fn main() -> i32 { let mut s = 0; for x in range(2, 7) { s = s + x; } ret s; }", 20);
}

TEST_F(RuntimeTest, ArrayReferenceReassignElement)
{
    expectRun("fn main() -> i32 { let mut a = [1, 2, 3]; let r = &mut a;"
              " r[0] = 9; ret r[0]; }",
        9);
}

TEST_F(RuntimeTest, DeepArithmeticNesting)
{
    expectRun("fn main() -> i32 { ret ((1 + 2) * (3 + 4)) - 5; }", 16);
}

TEST_F(RuntimeTest, MultiStatementFunction)
{
    expectRun("fn main() -> i32 { let a = 1; let b = 2; let c = a + b;"
              " let d = c * 3; ret d; }",
        9);
}

TEST_F(RuntimeTest, ArithmeticUnaryViaSubtract)
{
    expectRun("fn main() -> i32 { let a = 0 - 10; ret 0 - a; }", 10);
}

TEST_F(RuntimeTest, ComparisonChainVariables)
{
    expectRun("fn main() -> i32 { let a = 3; let b = 5; let c = 7;"
              " if a < b && b < c { ret 1; } ret 0; }",
        1);
}

TEST_F(RuntimeTest, FloatCompareGreater)
{
    expectRun("fn main() -> i32 { if 7.5 >= 7.5 { ret 1; } ret 0; }", 1);
}

TEST_F(RuntimeTest, CharRangeCheck)
{
    expectRun("fn main() -> i32 { let c = 'm';"
              " if c >= 'a' && c <= 'z' { ret 1; } ret 0; }",
        1);
}

TEST_F(RuntimeTest, EnumValueArmWithComputation)
{
    expectRun("enum E { A, B } fn main() -> i32 { let e = E::B;"
              " ret match e { A => 10 * 2, B => 20 + 1 }; }",
        21);
}

TEST_F(RuntimeTest, EnumMatchConsumesScrutinee)
{
    expectRun("enum O<T> { Some(T), None } fn main() -> i32 {"
              " let o = O::Some(5); let y = match o { Some(v) => v, None => 0 }; ret y; }",
        5);
}

TEST_F(RuntimeTest, StringMutateThenReadBack)
{
    expectRun("fn main() -> i32 { let mut s = String::from_lit(\"abc\");"
              " s.push_str(\"z\"); match s.index(3) { Some(c) => { ret c as i32; }, None => { ret 0; } } }",
        122);
}

TEST_F(RuntimeTest, GenericDoubleParam)
{
    expectRun("fn add2<T: Numeric>(a: T, b: T) -> T { ret a + b; }"
              " fn main() -> i32 { ret add2(3, 4); }",
        7);
}

TEST_F(RuntimeTest, GenericFunctionOnI64)
{
    // `T: Copy` because `x + x` consumes a by-value operand twice.
    expectRun("fn dbl<T: Numeric + Copy>(x: T) -> T { ret x + x; }"
              " fn main() -> i64 { let a = 4 as i64; ret dbl(a); }",
        8);
}

TEST_F(RuntimeTest, GlobalCharUsed)
{
    expectRun("let letter = 'q'; fn main() -> i32 { ret letter as i32; }", 113);
}

TEST_F(RuntimeTest, ArrayComparisonElement)
{
    expectRun("fn main() -> i32 { let a = [1, 5]; if a[0] < a[1] { ret 1; } ret 0; }", 1);
}

TEST_F(RuntimeTest, OpOverloadFloat)
{
    expectOutput("struct V { pub x: f64 } impl Add for V { fn add(self, o: Self) -> V {"
                 " ret V { x: self.x + o.x }; } } fn main() -> i32 {"
                 " let a = V { x: 1.5 }; let b = V { x: 2.5 };"
                 " print((a + b).x); println(); ret 0; }",
        "4.000000\n",
        0);
}

TEST_F(RuntimeTest, WhileCountingDown)
{
    expectRun("fn main() -> i32 { let mut n = 10; let mut s = 0;"
              " while n > 0 { s = s + n; n = n - 1; } ret s; }",
        55);
}

TEST_F(RuntimeTest, NestedWhileTwoCounters)
{
    expectRun("fn main() -> i32 { let mut i = 0; let mut pairs = 0;"
              " while i < 3 { let mut j = 0; while j < 2 { pairs = pairs + 1; j = j + 1; }"
              " i = i + 1; } ret pairs; }",
        6);
}

TEST_F(RuntimeTest, CompareStringsViaLen)
{
    expectRun("fn main() -> i32 { let a = String::from_lit(\"aa\");"
              " let b = String::from_lit(\"bbb\"); if a.len() < b.len() { ret 1; } ret 0; }",
        1);
}

// NOTE: matching a struct FIELD that holds an enum (`match s.e`) is not
// expressible — the match scrutinee must be a value binding, not a field access.
// No test for it.

TEST_F(RuntimeTest, GlobalCounterInMatch)
{
    expectRun("let hits = 0; enum E { A, B } fn main() -> i32 {"
              " let e = E::A; match e { A => { hits = hits + 1; }, B => { hits = hits + 2; } }"
              " ret hits; }",
        1);
}

// NOTE: arrays of structs are rejected (locked semantics: array elements are
// Copy-only, and structs are not Copy) — covered by ArrayOfNonCopyElementsRejected.

TEST_F(RuntimeTest, FloatLerpComposition)
{
    expectOutput("fn main() -> i32 { print(lerp(lerp(0.0, 10.0, 0.5), 100.0, 0.5));"
                 " println(); ret 0; }",
        "52.500000\n",
        0);
}

TEST_F(RuntimeTest, GlobalIncrementFunction)
{
    expectRun("let g = 0; fn bump() { g = g + 1; } fn main() -> i32 {"
              " bump(); bump(); bump(); ret g; }",
        3);
}

TEST_F(RuntimeTest, FloatDivisionPrecision)
{
    expectOutput("fn main() -> i32 { print(10.0 / 4.0); println(); ret 0; }",
        "2.500000\n",
        0);
}

TEST_F(RuntimeTest, ArraySumThroughRef)
{
    expectRun("fn main() -> i32 { let a = [1, 2, 3]; let r = &a;"
              " ret r[0] + r[1] + r[2]; }",
        6);
}

TEST_F(RuntimeTest, RecursionWithAccumulator)
{
    expectRun("fn sumto(n: i32, acc: i32) -> i32 { if n == 0 { ret acc; }"
              " ret sumto(n - 1, acc + n); } fn main() -> i32 { ret sumto(10, 0); }",
        55);
}

// (Enum-as-struct-field match is not expressible — see the note above.)

TEST_F(RuntimeTest, WhileWithCompoundCondition)
{
    expectRun("fn main() -> i32 { let mut i = 0; let mut s = 0;"
              " while i < 6 && s < 12 { i = i + 1; s = s + i; } ret s; }",
        15);
}

TEST_F(RuntimeTest, GenericEnumMethodOnValue)
{
    // Inline construction pins T for the generic unwrap_or.
    expectRun("fn main() -> i32 { ret unwrap_or(Option::Some(9), 0); }", 9);
}

TEST_F(RuntimeTest, BoolLiteralInMatch)
{
    expectRun("enum E { A, B } fn main() -> i32 { let e = E::B;"
              " let b = match e { A => true, B => false }; if b { ret 1; } ret 0; }",
        0);
}

TEST_F(RuntimeTest, StringEmptyLenAfterNew)
{
    expectRun("fn main() -> i32 { let s = String::new(); if s.len() == 0 { ret 1; } ret 0; }", 1);
}

TEST_F(RuntimeTest, SimpleArithmeticSub)
{
    expectRun("fn main() -> i32 { ret 50 - 12; }", 38);
}

TEST_F(RuntimeTest, SimpleComparisonEq)
{
    expectRun("fn main() -> i32 { if 5 == 5 { ret 1; } ret 0; }", 1);
}

TEST_F(RuntimeTest, SimpleIfTrue)
{
    expectRun("fn main() -> i32 { if true { ret 1; } ret 0; }", 1);
}

TEST_F(RuntimeTest, SimpleFunctionCall)
{
    expectRun("fn add(a: i32, b: i32) -> i32 { ret a + b; } fn main() -> i32 { ret add(2, 3); }", 5);
}

TEST_F(RuntimeTest, SimpleCharLiteral)
{
    expectRun("fn main() -> i32 { ret 'A' as i32; }", 65);
}

TEST_F(RuntimeTest, SimpleNegativeViaSubtract)
{
    expectRun("fn main() -> i32 { let a = 0 - 3; if a < 0 { ret 1; } ret 0; }", 1);
}

TEST_F(RuntimeTest, SimpleDoubleNestedLoops)
{
    expectRun("fn main() -> i32 { let mut n = 0; for i in range(1, 3) {"
              " for j in range(1, 3) { n = n + 1; } } ret n; }",
        4);
}

TEST_F(RuntimeTest, ModuleAliasImport)
{
    ASSERT_TRUE(compileMulti(
        "impt math_lib as m;\n"
        "fn main() -> i32 { ret m::double_it(21); }",
        {{"math_lib", "fn double_it(x: i32) -> i32 { ret x * 2; }"}}));
    EXPECT_EQ(linkAndRun(), 42);
}

TEST_F(RuntimeTest, ModuleTypeIsolation)
{
    // Two modules each define their own `struct Vec2` and `fn make` — the
    // module prefix keeps them from colliding.
    ASSERT_TRUE(compileMulti(
        "impt a;\n"
        "impt b;\n"
        "fn main() -> i32 { ret a::make(3) + b::make(4); }",
        {{"a", "struct Vec2 { pub x: i32 }\nfn make(v: i32) -> i32 { ret v; }"},
            {"b", "struct Vec2 { pub x: i32 }\nfn make(v: i32) -> i32 { ret v * 10; }"}}));
    EXPECT_EQ(linkAndRun(), 43);
}

// ── G: panic / never (the uninhabited type) ───────────────────────────────────
//
// panic(&i8) is a compiler builtin: it writes "panicked: <msg>" to stderr and
// calls libc abort(). Its result type is never, the uninhabited type, so it
// type-checks in ANY position (an argument, a return value, a match arm) while
// never producing a value. Everything after a diverging call in the same
// statement list is unreachable, and MIRBuilder::emit() drops it.
//
// ASSERTION NOTE: stdout must not be compared around a panic. abort() does not
// flush stdio, so whatever the program printed before diverging is lost; stderr
// is the observable channel (see expectPanic).

TEST_F(RuntimeTest, PanicAbortsWithMessage)
{
    expectPanic("fn main() -> i32 { panic(\"boom\"); ret 0; }", "panicked: boom");
}

// When EVERY value arm diverges the match itself is never and still coerces to
// the declared return type. (This used to store a valueless operand and trap
// inside LLVM.)
TEST_F(RuntimeTest, AllDivergingArmsMakeTheMatchNever)
{
    expectPanic("fn pick(o: Option<i32>) -> i32 {\n"
                "    ret match o { Some(v) => panic(\"some\"), None => panic(\"none\"), };\n"
                "}\n"
                "fn main() -> i32 { let o = Option::Some(1); ret pick(o); }",
        "panicked: some");
}

// Bottom coercion is uniform across the value positions: a never-valued
// initialiser, assignment and array element all satisfy the surrounding type.
TEST_F(RuntimeTest, NeverCoercesInLetInitializer)
{
    expectPanic("fn main() -> i32 { let x: i32 = panic(\"let-init\"); ret 0; }",
        "panicked: let-init");
}

TEST_F(RuntimeTest, NeverFunctionDivergingInsideWhileTrue)
{
    expectPanic("fn spin() -> never {\n"
                "    let mut i = 0;\n"
                "    while true { i = i + 1; if i > 3 { panic(\"stop\"); } }\n"
                "}\n"
                "fn main() -> i32 { spin(); ret 0; }",
        "panicked: stop");
}

TEST_F(RuntimeTest, UninferredGenericArgumentInLetRejected)
{
    expectCompileFail("fn main() -> i32 { let n: Option<i32> = Option::None; ret 0; }",
        "cannot infer the generic argument(s) of 'Option'");
    expectCompileFail("fn main() -> i32 { let n = Option::None; ret 0; }",
        "cannot infer the generic argument(s) of 'Option'");
}

TEST_F(RuntimeTest, PanicNameIsReserved)
{
    expectCompileFail("fn panic() { }\nfn main() -> i32 { ret 0; }",
        "is reserved by the compiler");
}

TEST_F(RuntimeTest, OptionUnwrapOnNoneAborts)
{
    expectPanic("fn nothing() -> Option<i32> { ret Option::None; }\n"
                "fn main() -> i32 { let n = nothing(); ret n.unwrap(); }",
        "panicked: called unwrap on a None value");
}

// A non-Copy payload is moved out of the enum and owned by the caller
// (exactly one drop of the String buffer).
TEST_F(RuntimeTest, OptionUnwrapNonCopyPayload)
{
    expectOutput("fn main() -> i32 {\n"
                 "    let o = Option::Some(String::from_lit(\"payload\"));\n"
                 "    let s = o.unwrap();\n"
                 "    print(s.to_cstr());\n"
                 "    println();\n"
                 "    ret 0;\n"
                 "}",
        "payload\n",
        0);
}

TEST_F(RuntimeTest, GenericEnumTwoTypesThroughGenericFunction)
{
    expectRun("enum Pair<A, B> { Both(A, B), Neither }\n"
              "fn pick<X, Y>(p: Pair<X, Y>) -> X {\n"
              "    match p { Both(a, b) => { ret a; }, Neither => { panic(\"empty\"); } }\n"
              "}\n"
              "fn main() -> i32 { let p = Pair::Both(9, 'y'); ret pick(p); }",
        9);
}

// ── J: definite assignment (a let without an initializer) ────────────────────
//
// Option B of the spec decision: a Move binding must have an initializer (the
// scope-exit drop would otherwise release an unconstructed value); a Copy binding
// may be declared without one, but every use must be definitely assigned —
// flow-merged with AND across if/match, conservatively reset across a loop.

TEST_F(RuntimeTest, UninitCopyBindingAssignThenRead)
{
    expectRun("fn main() -> i32 { let mut x: i32; x = 5; ret x; }", 5);
}

// The loop body may run zero times, so an assignment inside it does not make the
// binding definitely assigned afterwards (conservative, like Rust).
TEST_F(RuntimeTest, UninitAssignedOnlyInsideLoopRejected)
{
    expectCompileFail("fn main() -> i32 { let mut x: i32; let mut i = 0;\n"
                      "    while i < 3 { x = 1; i = i + 1; }\n"
                      "    ret x; }",
        "use of uninitialized value");
}

// Writing a FIELD through an uninitialized reference needs the binding first.
// Since `&mut T` stopped being Copy the code is rejected even earlier: the
// binding itself cannot be declared without an initializer (E3012).
TEST_F(RuntimeTest, UninitFieldWriteThroughUninitRefRejected)
{
    expectCompileFail("struct P { pub v: i32 }\n"
                      "fn main() -> i32 { let mut r: &mut P; r.v = 1; ret 0; }",
        "without an initializer");
}

// The Err path returns Err(e) from the enclosing function immediately: the
// statements after the operator must not run (the second one would otherwise add).
TEST_F(RuntimeTest, TryOperatorPropagatesErrAndSkipsRest)
{
    expectRun("fn bad() -> Result<i32, i32> { ret Result::Err(7); }\n"
              "fn f() -> Result<i32, i32> {\n"
              "    let v = bad()?;\n"
              "    let w = bad()?;\n"
              "    ret Result::Ok(v + w);\n"
              "}\n"
              "fn main() -> i32 { let r = f();\n"
              "    match r { Ok(v) => { ret v; }, Err(e) => { ret e; } } }",
        7);
}

// Non-Copy payloads travel through the operator on both paths exactly once.
TEST_F(RuntimeTest, TryOperatorNonCopyPayloads)
{
    expectOutput("fn make() -> Result<String, String> { ret Result::Ok(String::from_lit(\"payload\")); }\n"
                 "fn f() -> Result<String, String> { let a = make()?; ret Result::Ok(a); }\n"
                 "fn main() -> i32 { let r = f();\n"
                 "    match r { Ok(v) => { print(v.to_cstr()); }, Err(e) => { print(e.to_cstr()); } }\n"
                 "    println();\n"
                 "    ret 0;\n"
                 "}",
        "payload\n",
        0);
    expectOutput("fn bad() -> Result<i32, String> { ret Result::Err(String::from_lit(\"inner\")); }\n"
                 "fn f() -> Result<i32, String> { let v = bad()?; ret Result::Ok(v); }\n"
                 "fn main() -> i32 { let r = f();\n"
                 "    match r { Ok(v) => { print(v); }, Err(e) => { print(e.to_cstr()); } }\n"
                 "    println();\n"
                 "    ret 0;\n"
                 "}",
        "inner\n",
        0);
}

// Minimal JIT sanity check: a hand-built module that returns 42, with no
// dependency on the Lis compiler. If THIS crashes, the JIT setup itself is the
// problem rather than the module the compiler produced.
TEST_F(RuntimeTest, JitTrivialModule)
{
    auto ctx = std::make_unique<llvm::LLVMContext>();
    auto mod = std::make_unique<llvm::Module>("probe", *ctx);
    llvm::FunctionType *ft = llvm::FunctionType::get(llvm::Type::getInt32Ty(*ctx), {}, false);
    llvm::Function *fn = llvm::Function::Create(ft, llvm::Function::ExternalLinkage, "main", mod.get());
    llvm::BasicBlock *bb = llvm::BasicBlock::Create(*ctx, "entry", fn);
    llvm::IRBuilder<> ir(bb);
    ir.CreateRet(ir.getInt32(42));

    int code = RunModuleInJit(std::move(mod), std::move(ctx), nullptr, nullptr);
    EXPECT_EQ(code, 42);
}

// ── Vec: the standard library's growable array ────────────────────────────────
//
// vec.lis defines `struct Vec<T: Copy>` (a raw buffer + len/cap) and implements
// Index/IndexMut for it, so `v[i]` and `v[i] = x` work with no import beyond the
// type: `impt vec { Vec };` is enough. Growing doubles (0 → 4 → 8 → ...) and the
// buffer is released by the Drop impl. Elements must be Copy — a `Vec<String>`
// is rejected at compile time rather than leaking its elements.
//
// The construction spelling is `Vec<i32>::new()`: this language has no
// expected-type inference, so a bare `Vec::new()` cannot learn T from the
// variable's annotation (the same rule that makes `let x: Option<i32> =
// Option::None;` an error — see VecNewWithoutTypeArgsRejected below).

TEST_F(RuntimeTest, VecPushAndIndexSum)
{
    expectRun("impt vec { Vec };\n"
              "fn main() -> i32 { let mut v = Vec<i32>::new();\n"
              "    v.push(1); v.push(2); v.push(3);\n"
              "    ret v[0] + v[1] + v[2]; }",
        6);
}

TEST_F(RuntimeTest, VecResizeGrowsAndShrinks)
{
    // resize is how a program asks for a buffer of n elements without n pushes
    // (an FFT-sized array, say). Growing fills with copies, shrinking truncates
    // (free for a Copy element — there is nothing to destroy).
    expectRun("impt vec { Vec };\n"
              "fn main() -> i32 { let mut v = Vec<i32>::new();\n"
              "    v.resize(5, 7);\n"
              "    if v.len() != 5 { ret 1; }\n"
              "    if v[3] != 7 { ret 2; }\n"
              "    v[4] = 9;\n"
              "    v.resize(2, 0);\n"
              "    if v.len() != 2 { ret 3; }\n"
              "    v.push(11);\n"
              "    ret v[0] + v[2]; }",
        18);
}

TEST_F(RuntimeTest, VecFromElem)
{
    expectRun("impt vec { Vec };\n"
              "fn main() -> i32 { let mut v = Vec<i32>::from_elem(7, 5);\n"
              "    if v.len() != 5 { ret 1; }\n"
              "    if v[3] != 7 { ret 2; }\n"
              "    v[4] = 9;\n"
              "    ret v[4] + v[0]; }",
        16);
}

TEST_F(RuntimeTest, VecResizeNegativePanics)
{
    expectPanic("impt vec { Vec };\n"
                "fn main() -> i32 { let mut v = Vec<i32>::new(); v.resize(0 - 1, 0); ret 0; }",
        "Vec::resize with a negative length");
}

TEST_F(RuntimeTest, VecGrowsByDoubling)
{
    // 1000 elements through the doubling growth path, then read every one back
    // through `v[i]` (Index::at).
    expectRun("impt vec { Vec };\n"
              "fn main() -> i32 { let mut v = Vec<i32>::new();\n"
              "    let mut i = 0;\n"
              "    while i < 1000 { v.push(i); i = i + 1; }\n"
              "    if v.len() != 1000 { ret 1; }\n"
              "    if v.cap() < 1000 { ret 2; }\n"
              "    if v.is_empty() { ret 3; }\n"
              "    let mut s = 0; let mut j = 0;\n"
              "    while j < 1000 { s = s + v[j]; j = j + 1; }\n"
              "    ret s - 499500; }",
        0);
}

TEST_F(RuntimeTest, VecIndexMutWritesElements)
{
    // `v[0] = x` lowers to IndexMut::set; the read on the right-hand side of the
    // second write must not collide with it (the receiver of a read is checked,
    // not borrowed).
    expectRun("impt vec { Vec };\n"
              "fn main() -> i32 { let mut v = Vec<i32>::new();\n"
              "    v.push(1); v.push(2); v.push(3);\n"
              "    v[0] = 50;\n"
              "    v[2] = v[0] + 1;\n"
              "    ret v[0] + v[1] + v[2] - 103; }",
        0);
}

TEST_F(RuntimeTest, VecForLoopIteratesInOrder)
{
    // `for e in v` consumes the Vec (it implements Iterator<T> via next()).
    expectRun("impt vec { Vec };\n"
              "fn main() -> i32 { let mut v = Vec<i32>::new();\n"
              "    let mut i = 0;\n"
              "    while i < 5 { v.push(i * 2); i = i + 1; }\n"
              "    let mut s = 0;\n"
              "    for e in move v { s = s + e; }\n"
              "    ret s - 20; }",
        0);
}

TEST_F(RuntimeTest, VecPopReturnsOptionUntilEmpty)
{
    expectRun("impt vec { Vec };\n"
              "fn main() -> i32 { let mut v = Vec<i32>::new();\n"
              "    v.push(4); v.push(5);\n"
              "    let mut s = 0;\n"
              "    let mut go = true;\n"
              "    while go {\n"
              "        match v.pop() { Some(x) => { s = s + x; }, None => { go = false; } }\n"
              "    }\n"
              "    if v.len() != 0 { ret 1; }\n"
              "    ret s - 9; }",
        0);
}

TEST_F(RuntimeTest, VecInsertRemoveAndCheckedGet)
{
    expectRun("impt vec { Vec };\n"
              "fn main() -> i32 { let mut v = Vec<i32>::new();\n"
              "    v.push(1); v.push(2); v.push(3);\n"
              "    v.insert(1, 9);\n"
              "    if v.len() != 4 { ret 1; }\n"
              "    if v[0] != 1 || v[1] != 9 || v[2] != 2 || v[3] != 3 { ret 2; }\n"
              "    let mut rv = 0;\n"
              "    match v.remove(1) { Some(x) => { rv = x; }, None => { } }\n"
              "    if rv != 9 { ret 3; }\n"
              "    if v.len() != 3 { ret 4; }\n"
              "    if v[0] != 1 || v[1] != 2 || v[2] != 3 { ret 5; }\n"
              "    match v.remove(99) { Some(x) => { ret 6; }, None => { } }\n"
              "    match v.get(99) { Some(x) => { ret 7; }, None => { } }\n"
              "    let mut gv = 0;\n"
              "    match v.get(2) { Some(x) => { gv = x; }, None => { ret 8; } }\n"
              "    ret gv - 3; }",
        0);
}

TEST_F(RuntimeTest, VecClearResetsLengthAndKeepsCapacity)
{
    expectRun("impt vec { Vec };\n"
              "fn main() -> i32 { let mut v = Vec<i32>::new();\n"
              "    v.push(7); v.push(8);\n"
              "    let c = v.cap();\n"
              "    v.clear();\n"
              "    if v.len() != 0 { ret 1; }\n"
              "    if v.is_empty() == false { ret 2; }\n"
              "    if v.cap() != c { ret 3; }\n"
              "    v.push(9);\n"
              "    ret v[0] - 9; }",
        0);
}

TEST_F(RuntimeTest, VecAsStructField)
{
    expectRun("impt vec { Vec };\n"
              "struct Bag { pub items: Vec<i32>, pub name: i32 }\n"
              "fn main() -> i32 {\n"
              "    let mut b = Bag { items: Vec<i32>::new(), name: 7 };\n"
              "    b.items.push(5); b.items.push(6);\n"
              "    b.items[0] = 15;\n"
              "    if b.items.len() != 2 { ret 1; }\n"
              "    ret b.items[0] + b.items[1] + b.name - 28; }",
        0);
}

TEST_F(RuntimeTest, VecReturnedFromFunctionAndMoved)
{
    expectRun("impt vec { Vec };\n"
              "fn make(n: i32) -> Vec<i32> { let mut v = Vec<i32>::new();\n"
              "    let mut i = 0; while i < n { v.push(i); i = i + 1; } ret v; }\n"
              "fn main() -> i32 { let a = make(4); let b = a;\n"
              "    ret b[0] + b[3] - 3; }",
        0);
}

TEST_F(RuntimeTest, VecIndexOutOfBoundsAborts)
{
    // `v[i]` is the aborting accessor (like an array); `get` is the checked one.
    expectPanic("impt vec { Vec };\n"
                "fn main() -> i32 { let mut v = Vec<i32>::new(); v.push(1); ret v[3]; }",
        "Vec index out of bounds");
}

TEST_F(RuntimeTest, VecSetOutOfBoundsAborts)
{
    expectPanic("impt vec { Vec };\n"
                "fn main() -> i32 { let mut v = Vec<i32>::new(); v.push(1); v[5] = 2; ret 0; }",
        "Vec::set index out of bounds");
}

// ── Vec of NON-Copy elements ─────────────────────────────────────
//
// `Vec<T>` has no Copy bound: elements may own heap buffers (String, another
// Vec, a user struct with a Drop impl). The container destroys the elements it
// still owns — `clear` and the Drop impl, through the `__drop` builtin — each
// exactly once, and the `cursor` a `for` loop leaves behind (the moved-out
// prefix) is never destroyed twice.
//
// `v[i]` / `v[i] = x` / `get` hand the element OVER, so they exist only for Copy
// elements (`impl<T: Copy> ...`); a non-Copy container is read through
// `at_ref`/`at_mut` or emptied with `pop`/`remove`/`for`.

TEST_F(RuntimeTest, VecNonCopyPushPopAndPrint)
{
    expectOutput("impt vec { Vec };\n"
                 "fn main() -> i32 { let mut v = Vec<String>::new();\n"
                 "    v.push(String::from_lit(\"alpha\"));\n"
                 "    v.push(String::from_lit(\"beta\"));\n"
                 "    if v.len() != 2 { ret 1; }\n"
                 "    match v.pop() { Some(s) => { print(s.to_cstr()); println(); }, None => { ret 2; } }\n"
                 "    ret 0; }",
        "beta\n",
        0);
}

TEST_F(RuntimeTest, VecNonCopyForLoopKeepsOrder)
{
    // The loop MOVES each element out; the elements print in insertion order.
    expectOutput("impt vec { Vec };\n"
                 "fn main() -> i32 { let mut v = Vec<String>::new();\n"
                 "    v.push(String::from_lit(\"a\"));\n"
                 "    v.push(String::from_lit(\"bb\"));\n"
                 "    v.push(String::from_lit(\"ccc\"));\n"
                 "    for s in move v { print(s.to_cstr()); print(s.len()); }\n"
                 "    println();\n"
                 "    ret 0; }",
        "a1bb2ccc3\n",
        0);
}

// The drop counter every non-Copy test below is built on: a struct that counts
// its own destructor calls. A double drop or a leak shows up as a wrong count.
static const char *kDropCounterPrologue =
    "impt vec { Vec };\nimpt drop { Drop };\nimpt option { Option };\n"
    "let ctr = 0;\n"
    "struct Item { pub v: i32 }\n"
    "impl Drop for Item { fn drop(self) { ctr = ctr + 1; } }\n";

TEST_F(RuntimeTest, OverwritingBorrowedFieldDropsOldValue)
{
    expectRunWithPrologue(R"lis(
        struct Inner { pub item: Item }
        struct Outer { pub inner: Inner }
        fn replace(out: &mut Outer) {
            out.inner.item = Item { v: 2 };
            if ctr != 1 { panic("old item was not dropped"); }
            (*out).inner.item = Item { v: 3 };
        }
        fn main() -> i32 {
            {
                let mut out = Outer { inner: Inner { item: Item { v: 1 } } };
                replace(&mut out);
                if ctr != 2 || out.inner.item.v != 3 { ret 1; }
            }
            ret ctr - 3;
        }
    )lis",
        kDropCounterPrologue,
        0);
}

TEST_F(RuntimeTest, OverwritingOwnedGenericFieldDropsItAfterEvaluatingRhs)
{
    for (unsigned optimization : {0u, 2u})
    {
        emitOptLevel_ = optimization;
        expectRunWithPrologue(R"lis(
            struct Slot<T> { pub item: T }
            fn next() -> Item {
                if ctr != 0 { panic("old value dropped before evaluating the replacement"); }
                ret Item { v: 2 };
            }
            fn replace<T>(owner: Slot<T>, replacement: T) -> T {
                let mut slot = owner;
                slot.item = replacement;
                ret slot.item;
            }
            fn main() -> i32 {
                {
                    let mut slot = Slot { item: Item { v: 1 } };
                    slot.item = next();
                    if ctr != 1 || slot.item.v != 2 { ret 1; }
                    let result = replace(slot, Item { v: 3 });
                    if ctr != 2 || result.v != 3 { ret 2; }
                }
                ret ctr - 3;
            }
        )lis",
            kDropCounterPrologue,
            0);
    }
}

TEST_F(RuntimeTest, OverwritingConditionallyMovedOrDiscardedFieldDropsOnlyOwnedValue)
{
    expectRunWithPrologue(R"lis(
        struct Slot { pub item: Item, pub sibling: Item }
        fn replace(mode: i32) -> i32 {
            let start = ctr;
            let mut slot = Slot { item: Item { v: 1 }, sibling: Item { v: 3 } };
            while mode == 1 {
                let old = slot.item;
                let sibling = slot.sibling;
                if old.v != 1 || sibling.v != 3 { ret 1; }
                break;
            }
            if mode == 2 { slot.item; }
            slot.item = Item { v: 2 };
            if ctr != start + 1 + ((mode == 1) as i32) || slot.item.v != 2 { ret 2; }
            ret 0;
        }
        fn main() -> i32 {
            if replace(0) != 0 || replace(1) != 0 || replace(2) != 0 { ret 1; }
            ret ctr - 9;
        }
    )lis",
        kDropCounterPrologue,
        0);
}

TEST_F(RuntimeTest, OverwritingPartiallyMovedNestedFieldDropsRemainingChildren)
{
    expectRunWithPrologue(R"lis(
        struct Pair { pub first: Item, pub second: Item }
        struct Outer { pub pair: Pair, pub sibling: Item }
        fn main() -> i32 {
            {
                let mut outer = Outer {
                    pair: Pair { first: Item { v: 1 }, second: Item { v: 2 } },
                    sibling: Item { v: 3 }
                };
                let taken = outer.pair.first;
                outer.pair = Pair { first: Item { v: 4 }, second: Item { v: 5 } };
                if ctr != 1 || taken.v != 1 || outer.sibling.v != 3 { ret 1; }
            }
            ret ctr - 5;
        }
    )lis",
        kDropCounterPrologue,
        0);
}

TEST_F(RuntimeTest, OverwritingFieldsPreservesEnumAndCustomDestructorGlue)
{
    expectRunWithPrologue(R"lis(
        enum Choice { A(Item), B(Item), Empty }
        struct Owner { pub item: Item }
        impl Drop for Owner { fn drop(self) { ctr = ctr + 10; } }
        struct Outer { pub choice: Choice, pub owner: Owner }
        fn main() -> i32 {
            {
                let mut outer = Outer {
                    choice: Choice::B(Item { v: 1 }),
                    owner: Owner { item: Item { v: 2 } }
                };
                outer.choice = Choice::Empty;
                if ctr != 1 { ret 1; }
                outer.owner.item = Item { v: 3 };
                if ctr != 2 { ret 2; }
                outer.owner = Owner { item: Item { v: 4 } };
                if ctr != 12 { ret 3; }
            }
            ret ctr - 22;
        }
    )lis",
        kDropCounterPrologue,
        0);
}

TEST_F(RuntimeTest, FieldOverwriteRejectsAFieldInsideAMovedParent)
{
    expectCompileFail("struct Item { pub v: i32 } struct Inner { pub item: Item } struct Outer { pub inner: Inner }"
                      "fn main() { let mut outer = Outer { inner: Inner { item: Item { v: 1 } } };"
                      " let old = outer.inner; outer.inner.item = Item { v: 2 }; }",
        "use of moved value: 'outer'");
}

TEST_F(RuntimeTest, VecNonCopyDropRunsOncePerElement)
{
    // Leaving the block destroys the Vec, which destroys its three elements.
    expectRunWithPrologue(
        "fn main() -> i32 { { let mut v = Vec<Item>::new();\n"
        "    v.push(Item { v: 1 }); v.push(Item { v: 2 }); v.push(Item { v: 3 });\n"
        "    if v.len() != 3 { ret 1; } }\n"
        "    ret ctr - 3; }",
        kDropCounterPrologue,
        0);
}

TEST_F(RuntimeTest, VecNonCopyClearDestroysElements)
{
    expectRunWithPrologue(
        "fn main() -> i32 { let mut v = Vec<Item>::new();\n"
        "    v.push(Item { v: 1 }); v.push(Item { v: 2 });\n"
        "    v.clear();\n"
        "    if ctr != 2 { ret 1; }\n"
        "    if v.len() != 0 { ret 2; }\n"
        "    if v.is_empty() == false { ret 3; }\n"
        "    ret ctr - 2; }",
        kDropCounterPrologue,
        0);
}

TEST_F(RuntimeTest, VecNonCopyPartialIterationDoesNotDoubleDrop)
{
    // One element is moved out by next(), the next by pop(): two destructor runs
    // in total — the moved-out prefix must not be destroyed a second time by the
    // Vec's own drop.
    expectRunWithPrologue(
        "fn main() -> i32 { { let mut v = Vec<Item>::new();\n"
        "    v.push(Item { v: 1 }); v.push(Item { v: 2 });\n"
        "    let first = v.next();\n"
        "    if v.len() != 1 { ret 1; }\n"
        "    let second = v.pop();\n"
        "    match second { Some(x) => { if x.v != 2 { ret 2; } }, None => { ret 3; } }\n"
        "    if v.is_empty() == false { ret 4; } }\n"
        "    ret ctr - 2; }",
        kDropCounterPrologue,
        0);
}

TEST_F(RuntimeTest, VecNonCopyInsertRemoveKeepsOrderAndCounts)
{
    expectRunWithPrologue(
        "fn main() -> i32 { { let mut v = Vec<Item>::new();\n"
        "    v.push(Item { v: 1 }); v.push(Item { v: 2 }); v.push(Item { v: 3 });\n"
        "    v.insert(1, Item { v: 9 });\n"
        "    if v.len() != 4 { ret 1; }\n"
        "    if v.at_ref(0).v != 1 || v.at_ref(1).v != 9 { ret 2; }\n"
        "    if v.at_ref(2).v != 2 || v.at_ref(3).v != 3 { ret 3; }\n"
        "    let r = v.remove(1);\n"
        "    match r { Some(x) => { if x.v != 9 { ret 4; } }, None => { ret 5; } }\n"
        "    if v.len() != 3 { ret 6; }\n"
        "    if v.at_ref(1).v != 2 { ret 7; }\n"
        "    match v.remove(99) { Some(x) => { ret 8; }, None => { } } }\n"
        "    ret ctr - 4; }",
        kDropCounterPrologue,
        0);
}

TEST_F(RuntimeTest, VecNonCopyAtRefAndAtMut)
{
    // The only way to look at a non-Copy element without taking it out. The
    // borrow is untracked (documented), so this is also the test that the
    // returned reference really points into the buffer.
    expectRun("impt vec { Vec };\n"
              "fn main() -> i32 { let mut v = Vec<String>::new();\n"
              "    v.push(String::from_lit(\"hello\")); v.push(String::from_lit(\"hi\"));\n"
              "    if v.at_ref(0).len() != 5 { ret 1; }\n"
              "    let m = v.at_mut(1);\n"
              "    *m = String::from_lit(\"world!\");\n"
              "    if v.at_ref(1).len() != 6 { ret 2; }\n"
              "    ret 0; }",
        0);
}

TEST_F(RuntimeTest, VecNonCopyGrowKeepsEveryElement)
{
    // 100 pushes reallocate the buffer several times; each move is bitwise (the
    // element's ownership travels with it) and every element must survive.
    expectRun("impt vec { Vec };\n"
              "fn main() -> i32 { let mut v = Vec<String>::new();\n"
              "    let mut i = 0;\n"
              "    while i < 100 { v.push(String::from_lit(\"x\")); i = i + 1; }\n"
              "    if v.len() != 100 { ret 1; }\n"
              "    let mut j = 0;\n"
              "    while j < 100 { if v.at_ref(j).len() != 1 { ret 2; } j = j + 1; }\n"
              "    match v.pop() { Some(s) => { if s.len() != 1 { ret 3; } }, None => { ret 4; } }\n"
              "    ret v.len() - 99; }",
        0);
}

TEST_F(RuntimeTest, VecNonCopyNestedVecElements)
{
    // A Vec as an element: the inner buffers are owned by the outer container
    // and freed exactly once (a double free corrupts the heap and aborts).
    expectRun("impt vec { Vec };\n"
              "fn main() -> i32 { let mut outer = Vec<Vec<i32>>::new();\n"
              "    let mut a = Vec<i32>::new(); a.push(1); a.push(2);\n"
              "    outer.push(a);\n"
              "    let mut b = Vec<i32>::new(); b.push(3);\n"
              "    outer.push(b);\n"
              "    if outer.len() != 2 { ret 1; }\n"
              "    match outer.pop() { Some(inner) => { if inner[0] != 3 { ret 2; } },\n"
              "        None => { ret 3; } }\n"
              "    if outer.len() != 1 { ret 4; }\n"
              "    ret 0; }",
        0);
}

TEST_F(RuntimeTest, VecNonCopyAtRefOutOfBoundsAborts)
{
    expectPanic("impt vec { Vec };\n"
                "fn main() -> i32 { let mut v = Vec<String>::new();\n"
                "    v.push(String::from_lit(\"x\")); ret v.at_ref(3).len(); }",
        "Vec::at_ref index out of bounds");
}

// The index operators and get() hand the element OVER (by value), so a non-Copy
// element is rejected instead of being moved out of a container that keeps
// owning it — the double drop this whole design avoids.
TEST_F(RuntimeTest, VecIndexOnNonCopyElementRejected)
{
    expectCompileFail("impt vec { Vec };\n"
                      "fn main() -> i32 { let mut v = Vec<String>::new();\n"
                      "    v.push(String::from_lit(\"x\")); ret v[0].len(); }",
        "does not implement trait 'Copy'");
}

TEST_F(RuntimeTest, VecSetOnNonCopyElementRejected)
{
    expectCompileFail("impt vec { Vec };\n"
                      "fn main() -> i32 { let mut v = Vec<String>::new();\n"
                      "    v.push(String::from_lit(\"x\"));\n"
                      "    v[0] = String::from_lit(\"y\"); ret 0; }",
        "does not implement trait 'Copy'");
}

TEST_F(RuntimeTest, VecGetOnNonCopyElementRejected)
{
    expectCompileFail("impt vec { Vec };\n"
                      "fn main() -> i32 { let mut v = Vec<String>::new();\n"
                      "    v.push(String::from_lit(\"x\")); let o = v.get(0); ret 0; }",
        "does not implement trait 'Copy'");
}

TEST_F(RuntimeTest, VecIndexReadThroughMutBorrowRejected)
{
    // The receiver of a READ is checked against the live borrows (it does not
    // create one), so reading an element through an active `&mut` is rejected.
    expectCompileFail("impt vec { Vec };\n"
                      "fn main() -> i32 { let mut v = Vec<i32>::new(); v.push(1);\n"
                      "    let r = &mut v;\n"
                      "    let x = v[0];\n"
                      "    r.push(2);\n"
                      "    ret x; }",
        "borrowed as mutable");
}

TEST_F(RuntimeTest, VecMoveLeavesSourceUnusable)
{
    expectCompileFail("impt vec { Vec };\n"
                      "fn main() -> i32 { let mut a = Vec<i32>::new(); a.push(1);\n"
                      "    let b = a;\n"
                      "    ret a.len() + b.len(); }",
        "use of moved value");
}

TEST_F(RuntimeTest, VecNewWithoutTypeArgsRejected)
{
    // No expected-type inference: the annotation on the left cannot tell
    // `Vec::new()` what T is (same rule as `Option::None`), so the turbofish
    // spelling is required.
    expectCompileFail("impt vec { Vec };\n"
                      "fn main() -> i32 { let mut v: Vec<i32> = Vec::new(); v.push(1); ret v[0] - 1; }",
        "failed to infer generic static method params");
}

TEST_F(RuntimeTest, VecAcrossModules)
{
    // A module that returns a Vec, takes `&mut Vec<i32>` and reads one back.
    ASSERT_TRUE(compileMulti(
        "impt vec { Vec };\nimpt store { make, add_one, total };\n"
        "fn main() -> i32 { let mut v = make(3); add_one(&mut v);\n"
        "    if v.len() != 4 { ret 1; }\n"
        "    if v[3] != 1 { ret 2; }\n"
        "    ret total(&v) - 4; }",
        {{"store", "impt vec { Vec };\n"
                   "fn make(n: i32) -> Vec<i32> { let mut v = Vec<i32>::new();\n"
                   "    let mut i = 0; while i < n { v.push(i); i = i + 1; } ret v; }\n"
                   "fn add_one(v: &mut Vec<i32>) { v.push(v[0] + 1); }\n"
                   "fn total(v: &Vec<i32>) -> i32 { let mut s = 0; let mut i = 0;\n"
                   "    while i < v.len() { s = s + v[i]; i = i + 1; } ret s; }"}}));
    EXPECT_EQ(linkAndRun(), 0);
}

TEST_F(RuntimeTest, ExampleVec)
{
    // The Vec walkthrough: push/index/set/pop/get/insert/remove, a Vec field,
    // a for-loop over one, and clear (exit code 0 = every check held).
    expectExample("vec", 0);
}

// ── condition / scrutinee temporaries end with the condition ──────
//
// A method receiver is only RESERVED while the call is set up (two-phase), and a
// reservation is not relaxed for a write. A condition (or a match scrutinee) is
// fully evaluated before the body runs, so its reservations must be over by then
// — otherwise the body cannot touch the very receiver the condition asked about.

TEST_F(RuntimeTest, IfConditionReservationEndsBeforeTheBody)
{
    expectRun("impt vec { Vec };\n"
              "fn main() -> i32 { let mut v = Vec<i32>::new(); v.push(7); v.push(8);\n"
              "    let i = 1;\n"
              "    if i < v.len() { v[i] = 9; }\n"
              "    ret v[0] + v[1] - 16; }",
        0);
}

TEST_F(RuntimeTest, LoopConditionReservationEndsBeforeTheBody)
{
    expectRun("impt vec { Vec };\n"
              "fn main() -> i32 { let mut v = Vec<i32>::new(); v.push(1); v.push(2);\n"
              "    let mut i = 0;\n"
              "    while i < v.len() { v[i] = v[i] + 10; i = i + 1; }\n"
              "    ret v[0] + v[1] - 23; }",
        0);
}

TEST_F(RuntimeTest, MatchScrutineeReservationEndsBeforeTheArms)
{
    // The lisvm workaround (bind the call first, match the binding) is no longer
    // needed: the arms may use the argument the scrutinee borrowed.
    expectRun("fn bump(c: &mut i32) -> Result<i32, i32> { *c = *c + 1; ret Result::Ok(*c); }\n"
              "fn main() -> i32 { let mut c = 1;\n"
              "    match bump(&mut c) {\n"
              "        Ok(v) => { c = c + 10; if v != 2 { ret 1; } },\n"
              "        Err(e) => { ret 2; }\n"
              "    }\n"
              "    ret c - 12; }",
        0);
}

// ── unary value operators: - ! ~ + ──────────────────────────────
//
// '-' is defined on the numeric primitives, '!' on bool, '~' on the integers;
// '+x' is parsed and erased. None of them is overloadable yet (a Neg/Not trait
// pair lands separately), and all three bind tighter than any binary operator.

// '-' negates an i32/i64/f64 place, value, field, element or call.
TEST_F(RuntimeTest, UnaryNegationOnValues)
{
    expectRun("fn f(v: i32) -> i32 { ret v; }\n"
              "fn main() -> i32 { let x = 5;\n"
              "    if -x != 0 - 5 { ret 1; }\n"
              "    if - -x != 5 { ret 2; }\n"
              "    let a = [7, 8];\n"
              "    if -a[0] != 0 - 7 { ret 3; }\n"
              "    if -f(3) != 0 - 3 { ret 4; }\n"
              "    let s = S { v: 4 };\n"
              "    if -s.v != 0 - 4 { ret 5; }\n"
              "    ret 0; }\n"
              "struct S { pub v: i32 }\n",
        0);
}

// float negation lowers to fneg (not 0.0 - f, which is the same value here but
// a different instruction).
TEST_F(RuntimeTest, UnaryNegationOnFloats)
{
    expectRun("fn main() -> i32 { let f = 1.5;\n"
              "    if -f > 0.0 { ret 1; }\n"
              "    if (0.0 - -f) != 1.5 { ret 2; }\n"
              "    ret 0; }\n",
        0);
}

// '!' is logical not; it nests, and it is not the bit-complement of the
// integers (that is '~').
TEST_F(RuntimeTest, UnaryNotOnBool)
{
    expectRun("fn main() -> i32 { let b = true;\n"
              "    if !b { ret 1; }\n"
              "    if !false == false { ret 2; }\n"
              "    if !!b == false { ret 3; }\n"
              "    let b2 = !b;\n"
              "    if b2 { ret 4; }\n"
              "    ret 0; }\n",
        0);
}

// '~x' is the bitwise complement: ~x == -(x + 1).
TEST_F(RuntimeTest, UnaryBitNotOnIntegers)
{
    expectRun("fn main() -> i32 { let x = 5;\n"
              "    if ~x != 0 - 6 { ret 1; }\n"
              "    if ~0 != 0 - 1 { ret 2; }\n"
              "    if ~x + 6 != 0 { ret 3; }\n"
              "    ret 0; }\n",
        0);
}

// Unary operators bind tighter than every binary operator, but a parenthesised
// operand keeps its own grouping.
TEST_F(RuntimeTest, UnaryPrecedence)
{
    expectRun("fn main() -> i32 { let a = 3; let b = true;\n"
              "    if -a * 2 != 0 - 6 { ret 1; }\n"
              "    if !b && b { ret 2; }\n"
              "    if ~a + 4 != 0 { ret 3; }\n"
              "    if -(a + 2) != 0 - 5 { ret 4; }\n"
              "    ret 0; }\n",
        0);
}

// '-<literal>' folds into a negative literal, so a global initializer (which must
// be a literal) keeps working: 'let g = -5;'.
TEST_F(RuntimeTest, NegatedGlobalLiteral)
{
    expectRun("let g = -5;\n"
              "fn main() -> i32 { if g != 0 - 5 { ret 1; } ret g + 5; }\n",
        0);
}

// The three operators are defined on the primitives only: '-' on the numeric
// types, '!' on bool, '~' on the integers. char and the aggregate types have no
// unary operator (an overloadable trait pair is a separate change).
TEST_F(RuntimeTest, UnaryOperandTypesRejected)
{
    expectCompileFail("fn main() -> i32 { let b = true; let x = -b; ret 0; }\n",
        "operator '-' cannot be applied to type 'bool'");
    expectCompileFail("fn main() -> i32 { let x = !5; ret 0; }\n",
        "operator '!' cannot be applied to type 'int32'");
    expectCompileFail("fn main() -> i32 { let f = 1.5; let x = ~f; ret 0; }\n",
        "operator '~' cannot be applied to type 'float64'");
    expectCompileFail("fn main() -> i32 { let c = 'a'; let x = -c; ret 0; }\n",
        "operator '-' cannot be applied to type 'char'");
}

// ── compound assignment: x op= y ────────────────────────────────
//
// 'x op= y' means 'x = x op y' with the target place evaluated ONCE. The
// operand rules are the binary operator's, restricted to what lowers to a
// primitive binary op (no operator-trait overloading yet).

// 'x op= y' is 'x = x op y' for the five arithmetic operators.
TEST_F(RuntimeTest, CompoundAssignAllFiveOperators)
{
    expectRun("fn main() -> i32 { let mut x = 10;\n"
              "    x += 5; if x != 15 { ret 1; }\n"
              "    x -= 3; if x != 12 { ret 2; }\n"
              "    x *= 2; if x != 24 { ret 3; }\n"
              "    x /= 4; if x != 6 { ret 4; }\n"
              "    x %= 4; if x != 2 { ret 5; }\n"
              "    ret 0; }\n",
        0);
}

// The target can be any assignable place: a local, a field (through &mut self),
// an array element, a Vec element (the Index/IndexMut trait), a dereferenced
// reference and a module-level global.
TEST_F(RuntimeTest, CompoundAssignPlaces)
{
    expectRun("impt vec { Vec };\n"
              "let counter = 0;\n"
              "struct P { pub x: i32 }\n"
              "impl P { fn bump(self: &mut P) { self.x += 2; } }\n"
              "fn main() -> i32 {\n"
              "    let mut p = P { x: 1 }; p.bump();\n"
              "    if p.x != 3 { ret 1; }\n"
              "    let mut a = [1, 2, 3]; a[1] += 10;\n"
              "    if a[1] != 12 { ret 2; }\n"
              "    let mut v = Vec<i32>::new(); v.push(100); v[0] += 5;\n"
              "    if v[0] != 105 { ret 3; }\n"
              "    let mut z = 7; let r = &mut z; *r += 1;\n"
              "    if z != 8 { ret 4; }\n"
              "    counter += 4;\n"
              "    if counter != 4 { ret 5; }\n"
              "    let mut f = 1.5; f *= 2.0;\n"
              "    if f != 3.0 { ret 6; }\n"
              "    ret 0; }\n",
        0);
}

// The distinguishing property of a compound assignment: the target place is
// evaluated ONCE, so an index with a side effect runs a single time.
TEST_F(RuntimeTest, CompoundAssignEvaluatesItsIndexOnce)
{
    expectRun("impt vec { Vec };\n"
              "let calls = 0;\n"
              "fn idx() -> i32 { calls = calls + 1; ret 0; }\n"
              "fn main() -> i32 { let mut v = Vec<i32>::new(); v.push(1);\n"
              "    v[idx()] += 41;\n"
              "    if calls != 1 { ret 1; }\n"
              "    if v[0] != 42 { ret 2; }\n"
              "    ret 0; }\n",
        0);
}

// ... and it computes exactly what the expanded form computes.
TEST_F(RuntimeTest, CompoundAssignMatchesTheExplicitForm)
{
    expectRun("fn main() -> i32 { let mut a = 6; let mut b = 6;\n"
              "    a *= 7; b = b * 7;\n"
              "    if a != b { ret 1; }\n"
              "    let mut arr = [2, 4]; let mut arr2 = [2, 4];\n"
              "    arr[1] += 3; arr2[1] = arr2[1] + 3;\n"
              "    if arr[1] != arr2[1] { ret 2; }\n"
              "    ret 0; }\n",
        0);
}

// The operand rules are the binary operator's, plus the assignment's: the target
// must be mutable, the operator must exist for the type, and both operands must
// have that same type.
TEST_F(RuntimeTest, CompoundAssignRejectedShapes)
{
    expectCompileFail("fn main() -> i32 { let x = 1; x += 1; ret 0; }\n",
        "cannot assign to immutable variable");
    expectCompileFail("fn main() -> i32 { let mut b = true; b += true; ret 0; }\n",
        "operator '+=' cannot be applied to type 'bool'");
    expectCompileFail("fn main() -> i32 { let mut x = 1; x += 1.5; ret 0; }\n",
        "operands of '+=' must have the same type");
}

// ── for: borrow by default, consume with move ───────────────────
//
// 'for x in <place>' lends the collection - the loop walks it through iter()
// and each step hands out &T - while 'for x in move <place>' consumes it and
// hands out T. An rvalue (range(1, 5), Countdown::new(3)) can only be
// consumed. The lending form holds the borrow for the loop's whole duration.

// 'for e in v' LENDS a place: the loop walks v through iter() and hands out &T,
// so v is untouched and usable (even growable) once the loop is over.
TEST_F(RuntimeTest, ForBorrowsAPlaceAndKeepsItUsable)
{
    expectRun("impt vec { Vec };\n"
              "fn main() -> i32 { let mut v = Vec<i32>::new();\n"
              "    v.push(10); v.push(20); v.push(30);\n"
              "    let mut s = 0;\n"
              "    for e in v { s = s + *e; }\n"
              "    if s != 60 { ret 1; }\n"
              "    if v.len() != 3 { ret 2; }\n"
              "    v.push(40);\n"
              "    if v.len() != 4 { ret 3; }\n"
              "    ret 0; }\n",
        0);
}

// The lending form is what makes a Vec of Strings walkable without taking the
// elements out: each step hands out &String.
TEST_F(RuntimeTest, ForBorrowsNonCopyElements)
{
    expectOutput("impt vec { Vec };\n"
                 "fn main() -> i32 { let mut v = Vec<String>::new();\n"
                 "    v.push(String::from_lit(\"ab\")); v.push(String::from_lit(\"cde\"));\n"
                 "    for s in v { print(s.to_cstr()); print(s.len()); }\n"
                 "    println();\n"
                 "    if v.len() != 2 { ret 1; }\n"
                 "    ret 0; }\n",
        "ab2cde3\n",
        0);
}

// The collection stays borrowed for the whole loop: pushing in the body would
// reallocate the buffer under the iterator, so it is rejected (E4001).
TEST_F(RuntimeTest, ForBorrowBodyCannotMutateTheSource)
{
    expectCompileFail("impt vec { Vec };\n"
                      "fn main() -> i32 { let mut v = Vec<i32>::new(); v.push(1);\n"
                      "    for e in v { v.push(2); }\n"
                      "    ret 0; }\n",
        "because it is already borrowed");
}

// 'for x in move v' consumes the collection and hands out T by value - and the
// collection is gone afterwards.
TEST_F(RuntimeTest, ForMoveConsumesThePlace)
{
    expectRun("impt vec { Vec };\n"
              "fn main() -> i32 { let mut v = Vec<i32>::new();\n"
              "    v.push(1); v.push(2); v.push(3);\n"
              "    let mut s = 0;\n"
              "    for x in move v { s = s + x; }\n"
              "    ret s - 6; }\n",
        0);
    expectCompileFail("impt vec { Vec };\n"
                      "fn main() -> i32 { let mut v = Vec<i32>::new(); v.push(1);\n"
                      "    for x in move v { }\n"
                      "    ret v.len(); }\n",
        "use of moved value");
}

// range(1, 5) is an rvalue: it cannot be lent (the temporary dies with the
// binding), so a non-move loop over it consumes it - unchanged behaviour.
TEST_F(RuntimeTest, ForOverTemporaryStillConsumes)
{
    expectRun("fn main() -> i32 { let mut s = 0;\n"
              "    for i in range(1, 5) { s = s + i; }\n"
              "    ret s - 10; }\n",
        0);
}

// A field is a place too: 'for e in b.items' borrows the field.
TEST_F(RuntimeTest, ForOverFieldBorrowsTheField)
{
    expectRun("impt vec { Vec };\n"
              "struct Bag { pub items: Vec<i32> }\n"
              "fn main() -> i32 { let mut b = Bag { items: Vec<i32>::new() };\n"
              "    b.items.push(4); b.items.push(5);\n"
              "    let mut s = 0;\n"
              "    for e in b.items { s = s + *e; }\n"
              "    if s != 9 { ret 1; }\n"
              "    if b.items.len() != 2 { ret 2; }\n"
              "    ret 0; }\n",
        0);
}

// Nested lending loops keep both collections borrowed, independently.
TEST_F(RuntimeTest, ForBorrowNestedLoops)
{
    expectRun("impt vec { Vec };\n"
              "fn main() -> i32 { let mut a = Vec<i32>::new(); a.push(1); a.push(2);\n"
              "    let mut b = Vec<i32>::new(); b.push(10); b.push(20);\n"
              "    let mut s = 0;\n"
              "    for x in a { for y in b { s = s + *x * *y; } }\n"
              "    if a.len() != 2 || b.len() != 2 { ret 1; }\n"
              "    ret s - 90; }\n",
        0);
}

// A named value whose type is a pure ITERATOR (not a collection with an iter()
// method) must be consumed explicitly - the documented escape hatch.
TEST_F(RuntimeTest, ForNamedPureIteratorNeedsMove)
{
    expectCompileFail("fn main() -> i32 { let r = range(1, 3); let mut s = 0;\n"
                      "    for i in r { s = s + i; }\n"
                      "    ret s; }\n",
        "has no method 'iter'");
}

// ── let ... else ────────────────────────────────────────────────
//
// 'let x = f() else fallback;' binds the payload of an Option/Result and runs
// the fallback expression on the None/Err path. The fallback must have the
// payload's type (a diverging one is compatible through never).

// 'let x = maybe() else fallback;' binds the Some payload, or falls back on None.
// ── iter_mut: the API the CFG-based borrow checker unblocked ─────
//
// A `&mut T` derived from `self` and RETURNED from a method used to be rejected
// (E4001/E3002 by the tree-based checker), so the standard library had no
// mutable iterator and the docs recommended a `while i < v.len() { v[i] = ..; }`
// loop instead. With live ranges computed as CFG dataflow the pattern is legal
// and `Vec::iter_mut()` exists.

TEST_F(RuntimeTest, VecIterMutWritesThroughElements)
{
    // `Option` comes from the harness prologue; importing it again would be a
    // duplicate selective import (E3003).
    expectRun("impt vec { Vec };\n"
              "fn main() -> i32 { let mut v = Vec<i32>::new();\n"
              "    v.push(1); v.push(2); v.push(3);\n"
              "    let mut it = v.iter_mut();\n"
              "    match it.next() { Some(r) => { *r = 10; }, None => { ret 1; } }\n"
              "    match it.next() { Some(r) => { *r = 20; }, None => { ret 2; } }\n"
              "    if v[0] != 10 { ret 3; }\n"
              "    if v[1] != 20 { ret 4; }\n"
              "    if v[2] != 3 { ret 5; }\n"
              "    ret 0; }\n",
        0);
}

TEST_F(RuntimeTest, VecIterMutDrivesAConsumingForLoop)
{
    // The rvalue form: the loop consumes the iterator, and once it is over the
    // borrow of v is over too, so v is readable again.
    expectRun("impt vec { Vec };\n"
              "fn main() -> i32 { let mut v = Vec<i32>::new();\n"
              "    v.push(1); v.push(2);\n"
              "    for r in v.iter_mut() { *r = *r + 10; }\n"
              "    ret v[0] + v[1] - 23; }\n",
        0);
}

TEST_F(RuntimeTest, LetElseOptionBothPaths)
{
    expectRun("fn maybe(b: bool) -> Option<i32> { if b { ret Option::Some(5); } ret Option::None; }\n"
              "fn main() -> i32 {\n"
              "    let a = maybe(true) else 0;\n"
              "    if a != 5 { ret 1; }\n"
              "    let b = maybe(false) else 0;\n"
              "    if b != 0 { ret 2; }\n"
              "    let mut c = maybe(false) else 41;\n"
              "    c += 1;\n"
              "    if c != 42 { ret 3; }\n"
              "    ret 0; }\n",
        0);
}

// The same statement unwraps a Result (Ok payload, Err falls back).
TEST_F(RuntimeTest, LetElseResultBothPaths)
{
    expectRun("fn res(b: bool) -> Result<i32, i32> { if b { ret Result::Ok(9); } ret Result::Err(3); }\n"
              "fn main() -> i32 {\n"
              "    let a = res(true) else 0;\n"
              "    if a != 9 { ret 1; }\n"
              "    let b = res(false) else 0 - 1;\n"
              "    if b != 0 - 1 { ret 2; }\n"
              "    ret 0; }\n",
        0);
}

// The fallback is an expression evaluated on the miss path only.
TEST_F(RuntimeTest, LetElseEvaluatesItsFallbackOnlyOnTheMissPath)
{
    expectRun("let side = 0;\n"
              "fn fallback() -> i32 { side = side + 1; ret 7; }\n"
              "fn maybe(b: bool) -> Option<i32> { if b { ret Option::Some(5); } ret Option::None; }\n"
              "fn main() -> i32 {\n"
              "    let hit = maybe(true) else fallback();\n"
              "    if hit != 5 { ret 1; }\n"
              "    if side != 0 { ret 2; }\n"
              "    let miss = maybe(false) else fallback();\n"
              "    if miss != 7 { ret 3; }\n"
              "    if side != 1 { ret 4; }\n"
              "    ret 0; }\n",
        0);
}

// A diverging fallback (panic, ret, break/continue) satisfies the type check
// through never, and ends the program here.
TEST_F(RuntimeTest, LetElseDivergingFallbackPanics)
{
    expectPanic("fn maybe(b: bool) -> Option<i32> { if b { ret Option::Some(5); } ret Option::None; }\n"
                "fn main() -> i32 { let x = maybe(false) else panic(\"no value\"); ret x; }\n",
        "panicked: no value");
}

// The bound value is the payload BY VALUE: a non-Copy payload (String) moves
// into the binding instead of being copied out of the Option.
TEST_F(RuntimeTest, LetElseMovesANonCopyPayload)
{
    expectOutput("fn maybe(b: bool) -> Option<String> {\n"
                 "    if b { ret Option::Some(String::from_lit(\"hi\")); }\n"
                 "    ret Option::None; }\n"
                 "fn main() -> i32 {\n"
                 "    let s = maybe(true) else String::from_lit(\"none\");\n"
                 "    let t = maybe(false) else String::from_lit(\"none\");\n"
                 "    print(s.to_cstr()); print(t.to_cstr()); println();\n"
                 "    ret 0; }\n",
        "hinone\n",
        0);
}

// Only Option/Result unwrap this way (as with '?'), the fallback must have the
// payload's type, and a global initializer must stay a literal.
TEST_F(RuntimeTest, LetElseRejectedShapes)
{
    expectCompileFail("fn main() -> i32 { let x = 5 else 0; ret 0; }\n",
        "'let ... else' requires an 'Option' or 'Result' initializer");
    expectCompileFail("fn main() -> i32 { let x = Option::Some(1) else \"s\"; ret 0; }\n",
        "the fallback of 'let ... else' must have type");
    expectCompileFail("let g = Option::Some(1) else 0;\n"
                      "fn main() -> i32 { ret 0; }\n",
        "cannot use 'else'");
}

// ── ordered containers: map.lis / set.lis ────────────────────────────────────
//
// Map/Set/HashMap/HashSet are ordinary Lis code in the standard library, not
// compiler builtins, so they are NOT in the test prologue: every snippet below
// imports what it uses. These are also the only tests that reach the `__drop`
// builtin's ownership hand-off (map.lis releases entries with
// `let key = keys.take(i); __drop(key);`), which is why the String-keyed cases
// run through the subprocess path: a regression there is a double free, and an
// abort would take the whole JIT shard down with it.

TEST_F(RuntimeTest, MapBasicOperations)
{
    expectRun("impt map { Map };\n"
              "fn main() -> i32 { let mut m = Map<i32, i32>::new();\n"
              "    if !m.is_empty() { ret 1; }\n"
              "    if !is_none(m.insert(1, 10)) { ret 2; }\n"
              "    if !is_none(m.insert(2, 20)) { ret 3; }\n"
              "    if m.insert(2, 21).unwrap() != 20 { ret 4; }\n"
              "    if m.len() != 2 { ret 5; }\n"
              "    if !m.contains_key(&1) { ret 6; }\n"
              "    if m.contains_key(&3) { ret 7; }\n"
              "    if *m.get_ref(&2).unwrap() != 21 { ret 8; }\n"
              "    *m.get_mut(&2).unwrap() = 99;\n"
              "    if *m.get_ref(&2).unwrap() != 99 { ret 9; }\n"
              "    if m.remove(&2).unwrap() != 99 { ret 10; }\n"
              "    if !is_none(m.remove(&2)) { ret 11; }\n"
              "    if m.contains_key(&2) { ret 12; }\n"
              "    if m.len() != 1 { ret 13; }\n"
              "    if !m.check_invariants() { ret 14; }\n"
              "    ret 0; }",
        0);
}

TEST_F(RuntimeTest, MapIteratesInKeyOrder)
{
    // The tree walk is an IN-ORDER traversal, so iteration yields sorted keys
    // even though the insertion order is scrambled.
    expectOutput("impt map { Map };\n"
                 "fn main() -> i32 { let mut m = Map<i32, i32>::new();\n"
                 "    m.insert(3, 30); m.insert(1, 10); m.insert(2, 20);\n"
                 "    let mut it = m.iter();\n"
                 "    while true {\n"
                 "        match it.next() {\n"
                 "            Some(e) => { print(*e.key); print(\" \"); },\n"
                 "            None => { break; },\n"
                 "        }\n"
                 "    }\n"
                 "    ret 0; }",
        "1 2 3 ",
        0);
}

TEST_F(RuntimeTest, MapForLoopVisitsEveryEntryInOrder)
{
    // 'for e in m' is the desugar's borrowing form: it binds '&m', so the map is
    // still owned afterwards.
    expectOutput("impt map { Map };\n"
                 "fn main() -> i32 { let mut m = Map<i32, i32>::new();\n"
                 "    m.insert(2, 20); m.insert(1, 10);\n"
                 "    let mut acc = 0;\n"
                 "    for e in m { acc = acc + *e.key * 100 + *e.value; }\n"
                 "    print(acc);\n"
                 "    ret 0; }",
        "330",
        0);
}

TEST_F(RuntimeTest, MapIterationSortedForManyKeys)
{
    // 500 keys inserted in a scrambled order: the walk must be strictly
    // increasing, visit every key exactly once, and survive the removals.
    expectRun("impt map { Map };\n"
              "fn main() -> i32 { let mut m = Map<i32, i32>::new();\n"
              "    let mut i = 0;\n"
              "    while i < 500 { m.insert((i * 7919) % 500, i); i = i + 1; }\n"
              "    if m.len() != 500 { ret 1; }\n"
              "    if !m.check_invariants() { ret 2; }\n"
              "    let mut prev = 0 - 1;\n"
              "    let mut seen = 0;\n"
              "    let mut it = m.iter();\n"
              "    while true {\n"
              "        match it.next() {\n"
              "            Some(e) => {\n"
              "                if *e.key <= prev { ret 3; }\n"
              "                prev = *e.key;\n"
              "                seen = seen + 1;\n"
              "            },\n"
              "            None => { break; },\n"
              "        }\n"
              "    }\n"
              "    if seen != 500 { ret 4; }\n"
              "    if prev != 499 { ret 5; }\n"
              "    let mut j = 0;\n"
              "    while j < 500 { m.remove(&j).unwrap(); j = j + 1; }\n"
              "    if !m.is_empty() { ret 6; }\n"
              "    if !m.check_invariants() { ret 7; }\n"
              "    ret 0; }",
        0);
}

TEST_F(RuntimeTest, MapStringKeysClearAndRefill)
{
    // Droppable keys AND values, released through __drop, then the buffer is
    // reused: this is the case that double-freed before __drop learned to
    // consume its place.
    expectRunProc("impt map { Map };\n"
                  "fn main() -> i32 { let mut m = Map<String, String>::new();\n"
                  "    m.insert(String::from_lit(\"b\"), String::from_lit(\"two\"));\n"
                  "    m.insert(String::from_lit(\"a\"), String::from_lit(\"one\"));\n"
                  "    m.clear();\n"
                  "    if !m.is_empty() { ret 1; }\n"
                  "    m.insert(String::from_lit(\"c\"), String::from_lit(\"three\"));\n"
                  "    if m.len() != 1 { ret 2; }\n"
                  "    let v = m.remove(&String::from_lit(\"c\")).unwrap();\n"
                  "    if v.len() != 5 { ret 3; }\n"
                  "    ret 0; }",
        0);
}

TEST_F(RuntimeTest, MapStringKeysIterateInOrder)
{
    expectOutput("impt map { Map };\n"
                 "fn main() -> i32 { let mut m = Map<String, i32>::new();\n"
                 "    m.insert(String::from_lit(\"b\"), 2);\n"
                 "    m.insert(String::from_lit(\"a\"), 1);\n"
                 "    let mut it = m.iter();\n"
                 "    while true {\n"
                 "        match it.next() {\n"
                 "            Some(e) => { print(e.key.to_cstr()); print(\" \"); },\n"
                 "            None => { break; },\n"
                 "        }\n"
                 "    }\n"
                 "    ret 0; }",
        "a b ",
        0);
}

TEST_F(RuntimeTest, SetBasicOperations)
{
    expectRun("impt set { Set };\n"
              "fn main() -> i32 { let mut s = Set<i32>::new();\n"
              "    if !s.insert(3) { ret 1; }\n"
              "    if s.insert(3) { ret 2; }\n"
              "    if s.len() != 1 { ret 3; }\n"
              "    if !s.contains(&3) { ret 4; }\n"
              "    if s.contains(&4) { ret 5; }\n"
              "    if !s.remove(&3) { ret 6; }\n"
              "    if s.remove(&3) { ret 7; }\n"
              "    if !s.is_empty() { ret 8; }\n"
              "    if !s.check_invariants() { ret 9; }\n"
              "    ret 0; }",
        0);
}

TEST_F(RuntimeTest, SetIteratesInKeyOrder)
{
    expectOutput("impt set { Set };\n"
                 "fn main() -> i32 { let mut s = Set<i32>::new();\n"
                 "    s.insert(5); s.insert(1); s.insert(3); s.insert(5);\n"
                 "    let mut acc = 0;\n"
                 "    for k in s { print(*k); print(\" \"); acc = acc + *k; }\n"
                 "    print(acc);\n"
                 "    ret 0; }",
        "1 3 5 9",
        0);
}

// ── hash table: hashmap.lis ─────────────────────────────────────────────────

TEST_F(RuntimeTest, HashMapBasicOperations)
{
    expectRun("impt hashmap { HashMap };\n"
              "fn main() -> i32 { let mut h = HashMap<i32, i32>::new();\n"
              "    if !is_none(h.insert(1, 10)) { ret 1; }\n"
              "    if h.insert(1, 11).unwrap() != 10 { ret 2; }\n"
              "    if h.len() != 1 { ret 3; }\n"
              "    if !h.contains_key(&1) { ret 4; }\n"
              "    if *h.get_ref(&1).unwrap() != 11 { ret 5; }\n"
              "    *h.get_mut(&1).unwrap() = 12;\n"
              "    if *h.get_ref(&1).unwrap() != 12 { ret 6; }\n"
              "    if h.remove(&1).unwrap() != 12 { ret 7; }\n"
              "    if !h.is_empty() { ret 8; }\n"
              "    if h.contains_key(&1) { ret 9; }\n"
              "    ret 0; }",
        0);
}

TEST_F(RuntimeTest, HashMapIterationVisitsEveryEntry)
{
    // The walk order is the bucket order (deliberately unspecified), so the test
    // accumulates instead of printing: 50 distinct keys, values 0..49.
    expectRun("impt hashmap { HashMap };\n"
              "fn main() -> i32 { let mut h = HashMap<i32, i32>::new();\n"
              "    let mut i = 0;\n"
              "    while i < 50 { h.insert((i * 7) % 50, i); i = i + 1; }\n"
              "    if h.len() != 50 { ret 1; }\n"
              "    let mut total = 0;\n" // 'sum' is the iterator module's
              "    let mut seen = 0;\n"  // promoted name in the prologue
              "    let mut it = h.iter();\n"
              "    while true {\n"
              "        match it.next() {\n"
              "            Some(e) => { total = total + *e.value; seen = seen + 1; },\n"
              "            None => { break; },\n"
              "        }\n"
              "    }\n"
              "    if seen != 50 { ret 2; }\n"
              "    if total != 1225 { ret 3; }\n"
              "    ret 0; }",
        0);
}

TEST_F(RuntimeTest, HashMapStringKeysSurviveRemoval)
{
    // String keys hash through Hash and compare through PartialEq; the removal
    // path releases them with __drop (subprocess: a double free would abort).
    expectRunProc("impt hashmap { HashMap };\n"
                  "fn main() -> i32 { let mut h = HashMap<String, i32>::new();\n"
                  "    h.insert(String::from_lit(\"a\"), 1);\n"
                  "    h.insert(String::from_lit(\"b\"), 2);\n"
                  "    if h.remove(&String::from_lit(\"a\")).unwrap() != 1 { ret 1; }\n"
                  "    if h.len() != 1 { ret 2; }\n"
                  "    if *h.get_ref(&String::from_lit(\"b\")).unwrap() != 2 { ret 3; }\n"
                  "    h.clear();\n"
                  "    if !h.is_empty() { ret 4; }\n"
                  "    ret 0; }",
        0);
}

TEST_F(RuntimeTest, HashSetBasicOperations)
{
    expectRun("impt hashmap { HashSet };\n"
              "fn main() -> i32 { let mut s = HashSet<i32>::new();\n"
              "    if !s.insert(4) { ret 1; }\n"
              "    if s.insert(4) { ret 2; }\n"
              "    if s.len() != 1 { ret 3; }\n"
              "    if !s.contains(&4) { ret 4; }\n"
              "    if !s.remove(&4) { ret 5; }\n"
              "    if s.remove(&4) { ret 6; }\n"
              "    if !s.is_empty() { ret 7; }\n"
              "    ret 0; }",
        0);
}

TEST_F(RuntimeTest, MapKeyWithoutOrdRejected)
{
    // The order bounds live on the Map declaration, so instantiating it with a
    // type that has no Ord is rejected at the call site.
    expectCompileFail("impt map { Map };\n"
                      "struct K { pub v: i32 }\n"
                      "fn main() -> i32 { let mut m = Map<K, i32>::new(); ret m.len(); }\n",
        "does not implement trait");
}

TEST_F(RuntimeTest, HashMapKeyWithoutHashRejected)
{
    expectCompileFail("impt hashmap { HashMap };\n"
                      "struct K { pub v: i32 }\n"
                      "fn main() -> i32 { let mut h = HashMap<K, i32>::new(); ret h.len(); }\n",
        "does not implement trait");
}

// ── order statistics on the ordered Map ─────────────────────────
// count_less/rank/kth/pred/succ are one O(log n) descent over the subtree sizes
// the rotations maintain; check_invariants() verifies those sizes too.

TEST_F(RuntimeTest, MapOrderStatistics)
{
    expectRun("impt map { Map };\n"
              "fn main() -> i32 { let mut m = Map<i32, i32>::new();\n"
              "    m.insert(30, 0); m.insert(10, 0); m.insert(20, 0); m.insert(50, 0);\n"
              "    if m.count_less(&25) != 2 { ret 1; }\n"
              "    if m.rank(&20) != 2 { ret 2; }\n"
              "    if m.rank(&5) != 1 { ret 3; }\n"
              "    if *m.kth(1).unwrap() != 10 { ret 4; }\n"
              "    if *m.kth(4).unwrap() != 50 { ret 5; }\n"
              "    if *m.pred(&50).unwrap() != 30 { ret 6; }\n"
              "    if *m.succ(&30).unwrap() != 50 { ret 7; }\n"
              "    if !is_none(m.pred(&10)) { ret 8; }\n"
              "    if !m.check_invariants() { ret 9; }\n"
              "    ret 0; }",
        0);
}

TEST_F(RuntimeTest, MapOrderStatisticsSurviveRemovals)
{
    // Keys are exactly 0..499, inserted in a scrambled order, so the queries have
    // a closed-form answer: kth(i+1) == i and count_less(i) == i. Then every even
    // key is removed and only the 250 odd ones remain, in order.
    expectRun("impt map { Map };\n"
              "fn main() -> i32 { let mut m = Map<i32, i32>::new();\n"
              "    let n = 500;\n"
              "    let mut i = 0;\n"
              "    while i < n { m.insert((i * 7919) % n, 0); i = i + 1; }\n"
              "    if !m.check_invariants() { ret 1; }\n"
              "    if m.len() != n { ret 2; }\n"
              "    i = 0;\n"
              "    while i < n { if *m.kth(i + 1).unwrap() != i { ret 3; } if m.count_less(&i) != i { ret 4; } i = i + 1; }\n"
              "    i = 1;\n"
              "    while i < n - 1 { if *m.pred(&i).unwrap() != i - 1 { ret 5; } if *m.succ(&i).unwrap() != i + 1 { ret 6; } i = i + 1; }\n"
              "    i = 0;\n"
              "    while i < n { if i % 2 == 0 { m.remove(&i); } i = i + 1; }\n"
              "    if !m.check_invariants() { ret 7; }\n"
              "    if m.len() != n / 2 { ret 8; }\n"
              "    i = 0;\n"
              "    while i < n / 2 { if *m.kth(i + 1).unwrap() != i * 2 + 1 { ret 9; } if m.count_less(&(i * 2 + 1)) != i { ret 10; } i = i + 1; }\n"
              "    ret 0; }",
        0);
}

TEST_F(RuntimeTest, MapAsMultisetWithPairKeys)
{
    // The balanced-tree template problem in multiset form (insert / delete one /
    // rank / k-th / predecessor / successor). A Map key is UNIQUE, so each
    // occurrence gets its own (value, id) key — the usual competitive-programming
    // idiom, and the reason the rank/k-th here count OCCURRENCES. Duplicates of 5
    // make the difference visible: rank(5) is the FIRST occurrence's rank.
    expectOutputWithInput(
        // (Copy/Ord/PartialOrd are already promoted by the test prologue.)
        "impt map { Map };\n"
        "struct Pair { pub v: i32, pub id: i32 }\n"
        "impl Copy for Pair {}\n"
        "impl Ord for Pair {}\n"
        "impl PartialOrd for Pair {\n"
        "    fn lt(self: &Pair, other: &Pair) -> bool {\n"
        "        if self.v != other.v { ret self.v < other.v; }\n"
        "        ret self.id < other.id;\n"
        "    }\n"
        "    fn gt(self: &Pair, other: &Pair) -> bool {\n"
        "        if self.v != other.v { ret self.v > other.v; }\n"
        "        ret self.id > other.id;\n"
        "    }\n"
        "    fn le(self: &Pair, other: &Pair) -> bool { ret !self.gt(other); }\n"
        "    fn ge(self: &Pair, other: &Pair) -> bool { ret !self.lt(other); }\n"
        "}\n"
        "fn main() -> i32 { let mut m = Map<Pair, bool>::new();\n"
        "    let n = read_i32();\n"
        "    let mut nextId = 0;\n"
        "    let mut i = 0;\n"
        "    while i < n {\n"
        "        let opt = read_i32();\n"
        "        let x = read_i32();\n"
        "        let lo = Pair { v: x, id: 0 - 1 };\n"
        "        let hi = Pair { v: x, id: 2147483647 };\n"
        "        if opt == 1 { m.insert(Pair { v: x, id: nextId }, true); nextId = nextId + 1; }\n"
        "        else if opt == 2 { let victim = *m.kth(m.count_less(&lo) + 1).unwrap(); m.remove(&victim); }\n"
        "        else if opt == 3 { print(m.count_less(&lo) + 1); print(\"\\n\"); }\n"
        "        else if opt == 4 { print(m.kth(x).unwrap().v); print(\"\\n\"); }\n"
        "        else if opt == 5 { print(m.pred(&lo).unwrap().v); print(\"\\n\"); }\n"
        "        else { print(m.succ(&hi).unwrap().v); print(\"\\n\"); }\n"
        "        i = i + 1;\n"
        "    }\n"
        "    ret 0; }",
        "10\n"
        "1 106465\n"
        "4 1\n"
        "1 317721\n"
        "1 460929\n"
        "1 644985\n"
        "1 84185\n"
        "1 89851\n"
        "6 81968\n"
        "1 492737\n"
        "5 493598\n",
        "106465\n84185\n492737\n",
        0);
}

TEST_F(RuntimeTest, ExampleBalancedTree)
{
    // The balanced-tree template solution (Examples/balanced_tree.lis), with the
    // problem's own 10-operation sample inlined. Needs no prologue: the file
    // imports what it uses.
    std::ifstream in("Examples/balanced_tree.lis");
    ASSERT_TRUE(in.good()) << "cannot open Examples/balanced_tree.lis";
    std::stringstream ss;
    ss << in.rdbuf();
    ASSERT_TRUE(compile(ss.str(), "")) << "compilation failed";
    std::string out;
    EXPECT_EQ(jitRun(&out), 0);
    std::string normalized;
    for (char c : out)
        if (c != '\r') normalized += c;
    EXPECT_EQ(normalized, "106465\n84185\n492737\n");
}

// ── FFI: extern "C" declarations ───────────────────────────────
//
// FFI is OPT-IN: the fixture's default (like the judge's) is denied, so only the
// *Ffi helpers below enable it. Every positive test therefore also documents the
// command line spelling (--allow-ffi).

TEST_F(RuntimeTest, FfiStrlenOnLiteral)
{
    // Also proves the reserved-name carve-out: 'strlen' is a compiler-reserved
    // libc name, and an extern declaration is the one place allowed to bind it.
    expectRunFfi("extern \"C\" fn strlen(s: &i8) -> i64;\n"
                 "fn main() -> i32 { if strlen(\"hello\") == 5 as i64 { ret 0; } ret 1; }\n",
        0);
}

TEST_F(RuntimeTest, FfiAbsInt)
{
    expectRunFfi("#[link_name = \"abs\"] extern \"C\" fn cAbs(x: i32) -> i32;\n"
                 "fn main() -> i32 { ret cAbs(0 - 7); }\n",
        7);
}

TEST_F(RuntimeTest, FfiFmodDouble)
{
    // An f64 argument and an f64 result survive the boundary (the declaration is
    // built from the callee's signature, not from an opaque i8(...) prototype).
    expectOutputFfi("extern \"C\" fn fmod(x: f64, y: f64) -> f64;\n"
                    "fn main() -> i32 { print(fmod(7.5, 2.0)); ret 0; }\n",
        "1.500000",
        0);
}

TEST_F(RuntimeTest, FfiMutRefWritesThrough)
{
    // A &mut i8 parameter is a pointer C may write through; the borrow checker
    // already guarantees it is valid for the duration of the call.
    expectRunFfi("extern \"C\" fn memset(buf: &mut i8, c: i32, n: i64) -> *mut i8;\n"
                 "extern \"C\" fn strlen(s: &i8) -> i64;\n"
                 "fn main() -> i32 {\n"
                 "    #[i_know = \"byte buffer\"]\n"
                 "    let mut buf: [i8; 16] = [(0 as i8); 16];\n"
                 "    memset(&mut buf[0], 65, 3 as i64);\n"
                 "    if strlen(&buf[0]) == 3 as i64 { ret 0; } ret 1; }\n",
        0);
}

TEST_F(RuntimeTest, FfiVariadicSignatureSurvivesGenericSubstitution)
{
    ffiForThisTest_ = true;
    emitOptLevel_ = 0;
    ASSERT_TRUE(compile(R"lis(
        extern "C" fn snprintf(buf: &mut i8, n: i64, fmt: &i8, ...) -> i32;
        fn format<T>(tag: T, value: i32) -> i32 {
            #[i_know = "byte buffer"]
            let mut buf: [i8; 32] = [(0 as i8); 32];
            ret snprintf(&mut buf[0], 32 as i64, "%d", value);
        }
        fn main() -> i32 { ret format(true, 42); }
    )lis"));

    // Some ABIs pass these integers identically even with a lost ellipsis.
    auto *declaration = lastCompile_->module->getFunction("snprintf");
    ASSERT_NE(declaration, nullptr);
    EXPECT_TRUE(declaration->isVarArg());
    EXPECT_EQ(jitRun(), 2);
}

TEST_F(RuntimeTest, FfiIndirectCallPreservesVariadicTail)
{
    emitOptLevel_ = 0;
    expectRunFfi(R"lis(
        extern "C" fn snprintf(buf: &mut i8, n: i64, fmt: &i8, ...) -> i32;
        fn main() -> i32 {
            #[i_know = "byte buffer"]
            let mut buf: [i8; 32] = [(0 as i8); 32];
            let format = snprintf;
            ret format(&mut buf[0], 32 as i64, "%d-%s", 42, "ok");
        }
    )lis",
        5);
}

TEST_F(RuntimeTest, FfiVariadicSnprintf)
{
    // A C VARIADIC declaration: the fixed prefix is type-checked, the tail goes
    // through the default-argument promotions (i32/i64/f64/pointers only).
    expectRunFfi("extern \"C\" fn snprintf(buf: &mut i8, n: i64, fmt: &i8, ...) -> i32;\n"
                 "extern \"C\" fn strlen(s: &i8) -> i64;\n"
                 "fn main() -> i32 {\n"
                 "    #[i_know = \"byte buffer\"]\n"
                 "    let mut buf: [i8; 32] = [(0 as i8); 32];\n"
                 "    let written = snprintf(&mut buf[0], 32 as i64, \"%d-%s\", 42, \"ok\");\n"
                 "    if written != 5 { ret 1; }\n"
                 "    if strlen(&buf[0]) == 5 as i64 { ret 0; } ret 2; }\n",
        0);
}

TEST_F(RuntimeTest, FfiLinkNameBindsADifferentCSymbol)
{
    // #[link_name] is what lets a module wrap a libc name: the Lis name is
    // cMyExp, the C symbol is exp, and the wrapper below calls it in a loop.
    expectOutputFfi("#[link_name = \"exp\"] extern \"C\" fn cMyExp(x: f64) -> f64;\n"
                    "fn main() -> i32 { print(cMyExp(0.0)); ret 0; }\n",
        "1.000000",
        0);
}

TEST_F(RuntimeTest, FfiRequiresCapability)
{
    // The DEFAULT: user code without --allow-ffi may not declare extern (the
    // judge hands submissions no capability, so libc is out of reach).
    expectCompileFail("extern \"C\" fn strlen(s: &i8) -> i64;\n"
                      "fn main() -> i32 { ret 0; }\n",
        "need the FFI capability");
}

TEST_F(RuntimeTest, FfiCharBoolAndStructRejected)
{
    expectCompileFailFfi("extern \"C\" fn f(c: char) -> i32;\nfn main() -> i32 { ret 0; }\n",
        "cannot cross the C boundary");
    // A SCALAR bool is allowed since stage 1 (it crosses as C's _Bool; see
    // RuntimeTest5.cpp's FfiBoolScalarUsesCAbi) — only a bool FIELD of a
    // #[repr(C)] struct stays refused, where a size difference would shift every
    // later field.
    expectCompileFailFfi("struct S { pub v: i32 }\n"
                         "extern \"C\" fn f(s: S) -> i32;\nfn main() -> i32 { ret 0; }\n",
        "BEHIND A POINTER");
    // (A void RETURN is legal — that is C's "returns nothing" signature — but a
    // library type by value is not: String owns a buffer, and handing ownership of
    // it to C needs the explicit raw-pointer API of a later stage.)
    expectCompileFailFfi("extern \"C\" fn f(s: String) -> i32;\nfn main() -> i32 { ret 0; }\n",
        "cannot cross the C boundary");
}

TEST_F(RuntimeTest, FfiGenericAndBodyRejected)
{
    expectCompileFailFfi("extern \"C\" fn f<T>(x: T) -> i32;\nfn main() -> i32 { ret 0; }\n",
        "cannot be generic");
    expectCompileFailFfi("extern \"C\" fn f() -> i32 { ret 0; }\nfn main() -> i32 { ret 0; }\n",
        "cannot have a body");
}

TEST_F(RuntimeTest, FfiVariadicArgumentTypesRestricted)
{
    // C's default argument promotions: an f32 would silently become a double, an
    // i8 an int, so both are rejected — cast explicitly instead.
    expectCompileFailFfi("extern \"C\" fn printf(fmt: &i8, ...) -> i32;\n"
                         "fn main() -> i32 {\n"
                         "    #[i_know = \"f32 for the variadic test\"]\n"
                         "    let small = 1.5 as f32;\n"
                         "    ret printf(\"%f\", small); }\n",
        "passed through '...'");
}

TEST_F(RuntimeTest, FfiExternIsAValue)
{
    // Stage 0 refused this: the address of a C symbol materialised with the WRONG
    // signature (an opaque i8(...) prototype), so a function-pointer call through
    // it would have been a mis-call. lowerConst now declares the symbol from the
    // callee's own FunctionType, so an extern name is an ordinary function value --
    // which is what passing it as a CALLBACK (RuntimeTest5) needs.
    emitOptLevel_ = 0;
    expectRunProcFfi("#[link_name = \"strlen\"] extern \"C\" fn cLen(s: &i8) -> i64;\n"
                     "fn main() -> i32 {\n"
                     "    let f = cLen;\n"
                     "    if f(\"abc\") != 3 as i64 { ret 1; }\n"
                     "    ret 0;\n"
                     "}\n",
        0);
}

TEST_F(RuntimeTest, FfiConflictingRedeclarationRejected)
{
    // Two Lis names may bind the SAME C symbol only with the same signature:
    // LLVM keeps the first declaration, so a mismatch would silently mis-call.
    expectCompileFailFfi("extern \"C\" fn foo(x: i32) -> i32;\n"
                         "#[link_name = \"foo\"] extern \"C\" fn bar(y: f64) -> f64;\n"
                         "fn main() -> i32 { ret 0; }\n",
        "already declared with the signature");
}

TEST_F(RuntimeTest, UserFunctionNamedStrlenStillRejected)
{
    // The carve-out is limited to extern declarations: defining a Lis function
    // with a reserved libc name is still an error (the FFI flag changes nothing).
    expectCompileFailFfi("fn strlen(s: &i8) -> i64 { ret 0; }\n"
                         "fn main() -> i32 { ret 0; }\n",
        "reserved by the compiler");
}
