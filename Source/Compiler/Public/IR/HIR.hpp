/**
 * Copyright 2026, LiserverYang. All rights reserved.
 * MIT License.
 */

#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include "Analysiser/Scope.hpp"
#include "Analysiser/Symbol.hpp"
#include "Analysiser/Type.hpp"
#include "Core/SourcePosition.hpp"
#include "IR/HIRVisitor.hpp"

// ---------------------------------------------------------------------------
// Raw (unresolved) type reference — filled by HIRBuilder from the AST TypeNode,
// resolved into std::shared_ptr<Type> by HIRSemanticAnalyzer.
// ---------------------------------------------------------------------------
struct HIRRawType
{
    std::string name;
    bool isRef = false;
    bool isMutRef = false;
    bool isPresent = false;  // false = "not explicitly written"
    bool isPrimitive = true; // false = custom / struct type

    std::vector<HIRRawType> genericArgs;

    // Array type `[T; N]`: when isArray, `element` is T and `arraySize` is N.
    // A shared_ptr keeps this nested-by-value usable while HIRRawType is still
    // incomplete inside its own definition (optional<T> would require complete T).
    bool isArray = false;
    std::shared_ptr<HIRRawType> element;
    int64_t arraySize = 0;

    // Pointer type `*T` / `*mut T`: when isPtr, `element` is the pointee.
    bool isPtr = false;
    bool isMutPtr = false;

    // Function type `fn(A, B) -> R`: parameter types, plus the return type in
    // `element` (a shared_ptr so the struct stays usable while incomplete).
    bool isFunction = false;
    std::vector<HIRRawType> paramTypes;
};

/** A trait bound on a generic param, with optional concrete args. */
struct HIRGenericConstraint
{
    std::string traitName;
    std::vector<HIRRawType> args;
};

// ---------------------------------------------------------------------------
// Base nodes
// ---------------------------------------------------------------------------
class HIRNode
{
public:
    SourcePosition position;
    size_t length;
    virtual ~HIRNode() = default;
    virtual void accept(HIRVisitor *visitor) = 0;
};

class HIRExpr : public HIRNode
{
public:
    std::shared_ptr<Type> type; // filled by HIRSemanticAnalyzer
};

class HIRStmt : public HIRNode
{
};

// ---------------------------------------------------------------------------
class HIRProgram : public HIRNode
{
public:
    std::vector<std::unique_ptr<HIRNode>> items;
    void accept(HIRVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

// ---------------------------------------------------------------------------
class HIRNameRef : public HIRExpr
{
public:
    std::string name;
    Symbol *symbol = nullptr; // filled by HIRSemanticAnalyzer
    std::shared_ptr<Scope> scope;
    void accept(HIRVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

// ---------------------------------------------------------------------------
class HIRLiteral : public HIRExpr
{
public:
    enum class Kind
    {
        Int,
        Float,
        String,
        Bool,
        Char
    };
    Kind kind;
    std::variant<int64_t, double, std::string, bool, char> value;

    /// True when the source literal's numeric value overflowed the representation
    /// (e.g. an int64-overflowing integer). The builder falls the value back to
    /// 0/0.0 so the AST stays well-formed; the semantic analyzer reports the
    /// overflow as a clean error. The flag is carried (rather than logging in
    /// the builder) because sema's run() resets the error count before it
    /// visits — a builder-logged diagnostic would be silently discarded.
    bool overflowed = false;

    void accept(HIRVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

// ---------------------------------------------------------------------------
class HIRBinaryOp : public HIRExpr
{
public:
    enum class OpKind
    {
        Add,
        Sub,
        Mul,
        Div,
        Mod,
        Eq,
        Ne,
        Lt,
        Gt,
        Le,
        Ge,
        And,
        Or,
        BitAnd,
        BitOr,
        BitXor,
        ShiftLeft,
        ShiftRight
    };
    std::unique_ptr<HIRExpr> left;
    std::unique_ptr<HIRExpr> right;
    OpKind opKind;

    // ── operator overloading ──────────────────────────────────────────────
    /// Filled by sema when both operands are a struct/enum implementing the
    /// operator trait (`a + b` → `a.add(b)`). When non-null, MIRBuilder emits a
    /// call instead of an LLVM binary op.
    Symbol *operatorMethod = nullptr;                      // resolved method symbol
    std::shared_ptr<FunctionType> operatorMethodType;      // instantiated signature
    std::string operatorMethodName;                        // "<Struct>::add" (mono-ready)
    std::vector<std::shared_ptr<Type>> operatorStructArgs; // struct generic args

    /// `&i8 == &i8` / `!=` — CONTENT comparison. `&i8` is the language's C string
    /// (print_str / panic / String::from_lit all take one), so two of them
    /// compare as text, not as addresses. Lowered as `str_cmp(a, b) == 0`:
    /// operatorMethodName/Type carry that call, and this flag tells MIRBuilder
    /// the callee returns i32 while the OPERATOR yields bool.
    bool isStrCompare = false;
    /// The operator's source symbol (for diagnostics), e.g. "<".
    const char *opToString() const
    {
        switch (opKind)
        {
        case OpKind::Add: return "+";
        case OpKind::Sub: return "-";
        case OpKind::Mul: return "*";
        case OpKind::Div: return "/";
        case OpKind::Mod: return "%";
        case OpKind::Eq: return "==";
        case OpKind::Ne: return "!=";
        case OpKind::Lt: return "<";
        case OpKind::Gt: return ">";
        case OpKind::Le: return "<=";
        case OpKind::Ge: return ">=";
        case OpKind::And: return "&&";
        case OpKind::Or: return "||";
        case OpKind::BitAnd: return "&";
        case OpKind::BitOr: return "|";
        case OpKind::BitXor: return "^";
        case OpKind::ShiftLeft: return "<<";
        case OpKind::ShiftRight: return ">>";
        }
        return "?";
    }
    void accept(HIRVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

// ---------------------------------------------------------------------------
class HIRCast : public HIRExpr
{
public:
    std::unique_ptr<HIRExpr> expr;
    HIRRawType rawTargetType;         // set by HIRBuilder
    std::shared_ptr<Type> targetType; // filled by HIRSemanticAnalyzer
    // set by the `#[i_know]` statement attribute — relaxes the
    // integer-narrowing cast ERROR to a warning.
    bool iKnow = false;
    void accept(HIRVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

// ---------------------------------------------------------------------------
// A single HIRCall covers regular calls, instance-method calls, and static
// calls.  HIRBuilder sets callKind + the appropriate raw fields; the semantic
// analyser resolves callee, symbol, and type.
class HIRCall : public HIRExpr
{
public:
    enum class CallKind
    {
        Regular,
        Method,
        Static
    };
    CallKind callKind = CallKind::Regular;

    // Regular call: function expression
    std::unique_ptr<HIRExpr> callee;

    // Method call: receiver object + method name
    std::unique_ptr<HIRExpr> object;
    std::string methodName;

    // Static call: type name + method name (object is null, callee is null)
    std::string staticTypeName;

    /// `Type<Args>::method(...)` — the CLASS type's use-site generic arguments
    /// (`Vec<i32>::new()` → `[i32]`). Kept apart from `genericParams` (the
    /// METHOD's own turbofish) because the two are consumed differently: these
    /// instantiate the struct, those instantiate the method.
    std::vector<HIRRawType> staticGenericArgs;

    std::vector<HIRRawType> genericParams;
    std::vector<std::shared_ptr<Type>> typedGenericParams;

    std::vector<std::unique_ptr<HIRExpr>> args;

    /// Set once visit(HIRCall) has analyzed this node. Guards against
    /// double-analysis (a call used as a generic argument is walked a second
    /// time, and re-analysis would crash on a null `object`/`callee` after the
    /// first pass consumed them). Prefer this over testing `type != nullptr`,
    /// which conflates "not yet analyzed" with "analyzed to VOID".
    bool analyzed = false;

    void accept(HIRVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

// ---------------------------------------------------------------------------
class HIRMemberAccess : public HIRExpr
{
public:
    std::unique_ptr<HIRExpr> object;
    std::string memberName;
    Symbol *memberSymbol = nullptr;
    void accept(HIRVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

// ---------------------------------------------------------------------------
/// `a[i]` — array/pointer element access. Type (the element type) is filled by
/// sema; MIR lowers it to a `ProjectionKind::Index`.
///
/// A USER TYPE is indexed through the `Index<T>` / `IndexMut<T>` operator traits
/// instead (the only built-in spelling stays the projection for arrays and raw
/// pointers). Sema then fills the method fields below and MIR emits a CALL — an
/// index access through a trait is a value-returning method call, NOT a place.
class HIRIndexAccess : public HIRExpr
{
public:
    std::unique_ptr<HIRExpr> object;
    std::unique_ptr<HIRExpr> index;

    // ── operator-trait indexing (`v[i]`) ──────────────────────────────────────
    Symbol *indexMethod = nullptr;                 // `Index::at`
    std::string indexMethodName;                   // "vec$Vec::at" (mono-ready)
    std::shared_ptr<FunctionType> indexMethodType; // instantiated signature
    std::string setMethodName;                     // `IndexMut::set`, filled when
    std::shared_ptr<FunctionType> setMethodType;   // the node is an ASSIGN TARGET
    /// The receiver's struct generic args ([i32] for Vec$i32). They MUST travel
    /// with the call: MIRMonomorphization renames a call whose genericParams is
    /// non-empty to `x_Mono_<args>`, which is the only name codegen emits.
    std::vector<std::shared_ptr<Type>> indexStructArgs;
    std::vector<std::shared_ptr<Type>> setStructArgs;
    void accept(HIRVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

// ---------------------------------------------------------------------------
/// `[a, b, c]` — an array literal; all elements must share one type.
/// `[v; N]` — the repeat form: `elements` holds the single element expression
/// and `repeatCount` is its copy count (the element is evaluated ONCE).
class HIRArrayLiteral : public HIRExpr
{
public:
    std::vector<std::unique_ptr<HIRExpr>> elements;
    bool isRepeat = false;
    int64_t repeatCount = 0;
    void accept(HIRVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

// ---------------------------------------------------------------------------
class HIRStructInit : public HIRExpr
{
public:
    std::string structName;         // raw name — set by HIRBuilder
    Symbol *structSymbol = nullptr; // filled by HIRSemanticAnalyzer
    std::vector<std::pair<std::string, std::unique_ptr<HIRExpr>>> members;
    std::vector<HIRRawType> genericArgs;
    std::vector<std::shared_ptr<Type>> typedGenericParams;
    void accept(HIRVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

// ---------------------------------------------------------------------------
/// Construction of an enum variant: `option::some(5)` / unit `color::red`.
class HIRVariantInit : public HIRExpr
{
public:
    std::string enumName; // raw enum name — set by HIRBuilder
    std::string variantName;
    Symbol *enumSymbol = nullptr; // filled by HIRSemanticAnalyzer
    std::vector<std::unique_ptr<HIRExpr>> args;
    std::vector<HIRRawType> genericArgs;
    std::vector<std::shared_ptr<Type>> typedGenericParams;
    void accept(HIRVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

/// `expr?` — error propagation. Sema requires `expr` to be a `Result<_, E>` value
/// and the enclosing function to return a `Result<_, E>` with a compatible error
/// type; `type` is the `Ok` payload type. MIRBuilder lowers it to a tag test: the
/// `Ok` block yields the payload, the `Err` block builds `Err(payload)` into the
/// return slot and returns from the function.
class HIRTry : public HIRExpr
{
public:
    std::unique_ptr<HIRExpr> expr;
    void accept(HIRVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

// ---------------------------------------------------------------------------
class HIRRef : public HIRExpr
{
public:
    std::unique_ptr<HIRExpr> expr;
    bool isMutable = false;

    void accept(HIRVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

// ---------------------------------------------------------------------------
/// `*p` — dereference. A PLACE, exactly like HIRMemberAccess / HIRIndexAccess:
/// MIRBuilder turns it into a Deref projection, so it is readable (a Copy read;
/// a non-Copy pointee is E3017, a move out of a borrow) and assignable (only
/// through `&mut T`, which visit(HIRAssign) enforces).
///
/// The operand must be a reference: a raw pointer keeps the stdlib-only
/// `__deref` / `__deref_mut` bridge, so user code cannot turn an unverified
/// address into a value with `*`.
class HIRDeref : public HIRExpr
{
public:
    std::unique_ptr<HIRExpr> operand;
    void accept(HIRVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

// ---------------------------------------------------------------------------
/// A prefix VALUE operator: `-x`, `!x`, `~x`. `+x` never reaches
/// the HIR (the parser erases it). The operand is a value — all three operators
/// are defined on Copy types only, so no move bookkeeping is involved — and the
/// result has the operand's type except for `!`, which yields bool.
class HIRUnaryOp : public HIRExpr
{
public:
    enum class OpKind
    {
        Neg,   // -
        Not,   // !
        BitNot // ~
    };
    OpKind opKind;
    std::unique_ptr<HIRExpr> operand;
    void accept(HIRVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

// ---------------------------------------------------------------------------
class HIRBlock : public HIRStmt
{
public:
    std::vector<std::unique_ptr<HIRStmt>> stmts;
    std::shared_ptr<Scope> scope;
    void accept(HIRVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

// ---------------------------------------------------------------------------
class HIRVarDecl : public HIRStmt
{
public:
    std::string name;
    SourcePosition namePosition; // empty for compiler-generated bindings
    HIRRawType rawType;          // set by HIRBuilder (if explicit)
    bool hasExplicitType = false;
    std::shared_ptr<Type> type; // filled by HIRSemanticAnalyzer
    std::optional<std::unique_ptr<HIRExpr>> init;

    /// `let x = <Option/Result> else <expr>;` — the fallback branch, evaluated
    /// only when the initializer is None/Err. The expression's type
    /// must be the payload type (or never, for a diverging call).
    std::optional<std::unique_ptr<HIRExpr>> elseExpr;

    bool isMutable = false;
    bool isGlobal = false;
    Symbol *varSymbol = nullptr;

    /// `#[volatile(<address>)]` / `#[volatile(sym = <name>)]`: this global's storage
    /// IS the device. It has no initializer, and codegen emits no GlobalVariable for
    /// it -- the place lowers to the address itself.
    std::optional<uint64_t> volatileAddr;
    std::string volatileSym;
    bool isMemoryMapped() const
    {
        return volatileAddr.has_value() || !volatileSym.empty();
    }
    void accept(HIRVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

// ---------------------------------------------------------------------------
class HIRAssign : public HIRStmt
{
public:
    std::unique_ptr<HIRExpr> target;
    std::unique_ptr<HIRExpr> value;

    /// `x op= y`: the target is read with THIS operator and written
    /// back — the MIR lowers the place once, so it is exactly `x = x op y`
    /// without evaluating the target twice. `isCompound == false` is a plain
    /// `=` and ignores `compoundOp`.
    bool isCompound = false;
    HIRBinaryOp::OpKind compoundOp = HIRBinaryOp::OpKind::Add;
    /// The source spelling for diagnostics: "+=", "-=", "*=", "/=", "%=".
    const char *compoundOpToString() const
    {
        switch (compoundOp)
        {
        case HIRBinaryOp::OpKind::Add: return "+=";
        case HIRBinaryOp::OpKind::Sub: return "-=";
        case HIRBinaryOp::OpKind::Mul: return "*=";
        case HIRBinaryOp::OpKind::Div: return "/=";
        default: return "%=";
        }
    }
    void accept(HIRVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

// ---------------------------------------------------------------------------
class HIRIf : public HIRStmt
{
public:
    std::unique_ptr<HIRExpr> cond;
    std::unique_ptr<HIRBlock> thenBlock;
    std::optional<std::unique_ptr<HIRBlock>> elseBlock;
    void accept(HIRVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

// ---------------------------------------------------------------------------
class HIRMatch : public HIRExpr
{
public:
    struct Arm
    {
        std::string variantName; // "" for a wildcard arm
        bool isWildcard = false;
        std::vector<std::pair<std::string, std::shared_ptr<Type>>> bindings; // name + payload type (filled by sema)
        std::unique_ptr<HIRBlock> body;                                      // block arm (void)
        std::unique_ptr<HIRExpr> tailValue;                                  // expression arm (value)
    };

    std::unique_ptr<HIRExpr> scrutinee;
    std::vector<Arm> arms;
    void accept(HIRVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

// ---------------------------------------------------------------------------
/// A loop. `for` has no representation of its own: HIRBuilder desugars it
/// into `while true { let __opt = __it.next(); match __opt { ... } }`, so
/// every HIRLoop reaching the later stages is a while (with a condition;
/// the desugared form uses the literal `true`).
class HIRLoop : public HIRStmt
{
public:
    std::optional<std::unique_ptr<HIRExpr>> cond;
    std::unique_ptr<HIRBlock> body;
    void accept(HIRVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

// ---------------------------------------------------------------------------
class HIRReturn : public HIRStmt
{
public:
    std::optional<std::unique_ptr<HIRExpr>> value;
    void accept(HIRVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

// ---------------------------------------------------------------------------
class HIRExprStmt : public HIRStmt
{
public:
    std::unique_ptr<HIRExpr> expr;
    void accept(HIRVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

// ---------------------------------------------------------------------------
class HIRBreak : public HIRStmt
{
public:
    void accept(HIRVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

// ---------------------------------------------------------------------------
class HIRContinue : public HIRStmt
{
public:
    void accept(HIRVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

// ---------------------------------------------------------------------------
class HIRFunction : public HIRNode
{
public:
    std::string name;

    // Raw info — set by HIRBuilder
    std::vector<std::pair<std::string, HIRRawType>> rawParams;
    HIRRawType rawReturnType;
    bool hasReturnType = false;

    // Self param info (for methods)
    bool hasSelf = false;
    bool selfIsRef = false;
    bool selfIsMut = false;
    std::shared_ptr<Type> selfType; // filled by HIRSemanticAnalyzer

    // Resolved — filled by HIRSemanticAnalyzer
    std::vector<std::pair<std::string, std::shared_ptr<Type>>> params;
    std::vector<std::shared_ptr<GenericParamType>> gParams;
    std::unordered_map<std::string, std::vector<HIRGenericConstraint>> unsolveConstraints;
    std::shared_ptr<Type> returnType;
    std::shared_ptr<Type> type;

    std::unique_ptr<HIRBlock> body;
    Symbol *funcSymbol = nullptr;

    bool isMethod = false;
    bool isStatic = false;
    bool isTraitMethod = false;
    bool isGeneric = false;

    // ── FFI ─────────────────────────────────────────────────────
    /// `extern "C" fn ...;`: a C symbol declaration. `name` is then the BARE C
    /// name (no module prefix) and the function has no body.
    bool isExtern = false;
    /// The C symbol to call (`#[link_name]`, else the declaration's own name).
    std::string cName;
    /// A C variadic signature (the parameter list ended with `...`).
    bool isVariadic = false;
    /// `export fn`: a DEFINITION C may call. Like an extern it keeps
    /// its bare name (the emitted symbol), unlike an extern it has a body.
    bool isExport = false;
    std::string associatedStruct;
    std::string associatedTrait;

    void accept(HIRVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

// ---------------------------------------------------------------------------
class HIRStruct : public HIRNode
{
public:
    struct Member
    {
        std::string name;
        HIRRawType rawType;         // set by HIRBuilder
        std::shared_ptr<Type> type; // filled by HIRSemanticAnalyzer
        bool isPublic = false;
    };

    std::string name;
    std::vector<Member> members;
    std::vector<Symbol *> implementedTraits;
    bool isGeneric;

    /// #[repr(C)] -- see StructDef::isReprC. Carried into CustomType so the FFI
    /// whitelist can answer "may this struct go to C by value?".
    bool isReprC = false;
    /// #[repr(C, packed)] — no padding; see StructDef::isPacked.
    bool isPacked = false;

    /// #[volatile] -- see StructDef::isVolatile. Carried into CustomType so the
    /// lowering can ask "is an access through this type a volatile one?" while it
    /// walks a place, which is what makes the answer survive a reference, a method
    /// receiver or a parameter.
    bool isVolatile = false;

    std::vector<std::shared_ptr<GenericParamType>> gParams;
    std::unordered_map<std::string, std::vector<HIRGenericConstraint>> unsolveConstraints;
    Symbol *structSymbol = nullptr;
    void accept(HIRVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

// ---------------------------------------------------------------------------
class HIREnum : public HIRNode
{
public:
    struct Variant
    {
        std::string name;
        std::vector<HIRRawType> payloadRawTypes;         // set by HIRBuilder
        std::vector<std::shared_ptr<Type>> payloadTypes; // filled by sema
    };

    std::string name;
    std::vector<Variant> variants;
    bool isGeneric = false;

    std::vector<std::shared_ptr<GenericParamType>> gParams;
    std::unordered_map<std::string, std::vector<HIRGenericConstraint>> unsolveConstraints;
    Symbol *enumSymbol = nullptr;
    void accept(HIRVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

// ---------------------------------------------------------------------------
class HIRTrait : public HIRNode
{
public:
    std::string name;
    bool isGeneric = false;
    std::vector<std::shared_ptr<GenericParamType>> gParams;
    std::unordered_map<std::string, std::vector<HIRGenericConstraint>> unsolveConstraints;
    std::vector<std::unique_ptr<HIRFunction>> methods;
    Symbol *traitSymbol = nullptr;
    void accept(HIRVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

// ---------------------------------------------------------------------------
class HIRImpl : public HIRNode
{
public:
    std::string structName;
    std::optional<std::string> traitName;
    std::vector<std::unique_ptr<HIRFunction>> methods;
    std::vector<std::shared_ptr<GenericParamType>> gParams;
    std::unordered_map<std::string, std::vector<HIRGenericConstraint>> unsolveConstraints;
    std::vector<HIRRawType> traitGenericArgs;
    std::vector<HIRRawType> structGenericArgs;
    void accept(HIRVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

// ---------------------------------------------------------------------------
class HIRImport : public HIRNode
{
public:
    std::vector<std::string> path;
    std::optional<std::vector<std::string>> symbols;
    std::optional<std::string> alias;
    void accept(HIRVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

void printHIR(HIRNode *node);
