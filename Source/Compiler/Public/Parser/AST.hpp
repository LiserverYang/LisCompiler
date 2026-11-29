/**
 * Copyright 2025, LiserverYang. All rights reserved.
 * The definations of all kinds of AST type
 */

#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "ASTVisitor.hpp"
#include "Analysiser/Type.hpp"
#include "Core/SourcePosition.hpp"

class Scope;

// The base class of AST, all kinds of ASTNode should inheritance it
class ASTNode
{
public:
    SourcePosition position;
    size_t length;
    virtual ~ASTNode() = default;
    virtual void accept(ASTVisitor *visitor) = 0;
};

class Expr : public ASTNode
{
public:
    std::shared_ptr<Type> type;
};

class Stmt : public ASTNode
{
};

class TypeNode;
class FunctionDef;
class StructImpl;

/**
 * Program is the root of AST
 */
class Program : public ASTNode
{
public:
    std::vector<std::unique_ptr<ASTNode>> globalStatements;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

/** A trait bound on a generic param, optionally with concrete args: `Iterator<i32>`. */
struct GenericConstraint
{
    std::string name;
    std::vector<std::unique_ptr<TypeNode>> args;
};

class GenericParam : public ASTNode
{
public:
    std::string name;
    std::vector<GenericConstraint> constraints;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class ModulePath : public ASTNode
{
public:
    std::vector<std::string> pathSegments;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class TypeNode : public ASTNode
{
public:
    enum class TypeKind
    {
        Primitive,
        Custom,
        ModuleQualified,
        /// `fn(T, U) -> R` — a CALLBACK type. The language has had
        /// function-typed VALUES forever (`let f = foo;` infers one), but no way to
        /// WRITE the type; an FFI declaration (qsort's comparator) needs to.
        Function
    };

    bool isReference = false;
    bool isMutReference = false;
    TypeKind kind;
    std::string typeName; // base type name or idenfiter
    std::unique_ptr<ModulePath> modulePath;
    std::shared_ptr<Type> semanticType;
    std::vector<std::unique_ptr<TypeNode>> genericArgs;

    // Array type `[T; N]`: when isArray, elementType holds T and arraySize is N.
    bool isArray = false;
    std::unique_ptr<TypeNode> elementType;
    int64_t arraySize = 0;

    // Pointer type `*T` / `*mut T`: when isPointer, pointee holds T.
    bool isPointer = false;
    bool isMutPointer = false;
    std::unique_ptr<TypeNode> pointee;

    // Function type `fn(A, B) -> R`: when kind == Function, these hold the
    // parameter and return types (an empty returnType means void).
    std::vector<std::unique_ptr<TypeNode>> paramTypes;
    std::unique_ptr<TypeNode> returnType;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class ImportStmt : public ASTNode
{
public:
    std::unique_ptr<ModulePath> modulePath;
    std::optional<std::vector<std::string>> symbols; // nullopt means import all
    std::optional<std::string> alias;                // nullopt mean import as global

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class MemberVarDef : public ASTNode
{
public:
    bool isPublic;
    std::string name;
    std::unique_ptr<TypeNode> type;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class StructDef : public ASTNode
{
public:
    std::string name;
    std::vector<std::unique_ptr<MemberVarDef>> members;
    std::vector<std::unique_ptr<GenericParam>> genericParams;
    Symbol *symbol;

    /// #[repr(C)]: the declaration promises the C layout. The
    /// compiler's struct layout already IS the C one for C-typed fields (fields
    /// in declaration order, natural alignment, unpacked -- see TypeHelper.cpp's
    /// Custom case), so the attribute is not a new layout algorithm: it is the
    /// WITNESS that lets the struct cross the C boundary by value.
    bool isReprC = false;
    /// `#[repr(C, packed)]`: the C layout with NO padding (the C side gets this
    /// from #pragma pack(1)). Such a struct may only cross the FFI boundary behind
    /// a pointer -- an unaligned field must not be handed to C by value.
    bool isPacked = false;

    /// `#[volatile]`: every access through this type is a VOLATILE one -- it must
    /// not be elided, merged or reordered against another volatile access. This is
    /// how a device register block is described; the ADDRESS is a separate promise
    /// (`#[volatile(<addr>)]` on the global that holds it).
    bool isVolatile = false;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

/// One variant of an enum: `some(T, U)` or a unit variant `none`.
class EnumVariant : public ASTNode
{
public:
    std::string name;
    std::vector<std::unique_ptr<TypeNode>> payloadTypes;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

/// `enum option<T> { some(T), none }` — a tagged-union declaration.
class EnumDef : public ASTNode
{
public:
    std::string name;
    std::vector<std::unique_ptr<EnumVariant>> variants;
    std::vector<std::unique_ptr<GenericParam>> genericParams;
    Symbol *symbol;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class TraitDef : public ASTNode
{
public:
    std::string name;
    std::vector<std::unique_ptr<MemberFunctionDef>> methods;
    std::vector<std::unique_ptr<GenericParam>> genericParams;
    Symbol *symbol;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class Param : public ASTNode
{
public:
    std::string name;
    std::optional<std::unique_ptr<TypeNode>> type;
    std::shared_ptr<Type> semanticType;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class SelfParam : public ASTNode
{
public:
    bool isRef;
    bool isMut;
    std::optional<std::unique_ptr<TypeNode>> type;
    std::shared_ptr<Type> semanticType;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class MemberFunctionDef : public ASTNode
{
public:
    std::string name;
    std::string structName;
    std::string traitName;
    std::optional<std::unique_ptr<SelfParam>> selfParam;
    std::vector<std::unique_ptr<Param>> params;
    std::optional<std::unique_ptr<TypeNode>> returnType;
    std::vector<std::unique_ptr<GenericParam>> genericParams;
    std::optional<std::unique_ptr<Stmt>> body; // CompoundStmt, trait can be null
    std::shared_ptr<Type> declaredReturnType;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class StructImpl : public ASTNode
{
public:
    std::string structName;
    std::vector<std::unique_ptr<MemberFunctionDef>> methods;
    std::optional<std::string> traitName;
    std::vector<std::unique_ptr<TypeNode>> traitGenericArgs;
    std::vector<std::unique_ptr<GenericParam>> genericParams;
    std::vector<std::unique_ptr<TypeNode>> structGenericArgs;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class FunctionDef : public ASTNode
{
public:
    std::string name;
    std::vector<std::unique_ptr<Param>> params;
    std::optional<std::unique_ptr<TypeNode>> returnType;
    std::unique_ptr<Stmt> body; // CompoundStmt
    Symbol *symbol;
    std::shared_ptr<Type> type;
    std::vector<std::unique_ptr<GenericParam>> genericParams;

    // ── FFI ─────────────────────────────────────────────────────
    /// `extern "C" fn ...;` — a DECLARATION of a C symbol: no body, and the
    /// module does not own the name (it is not module-prefixed).
    bool isExtern = false;
    /// The C symbol to call. Defaults to `name`; `#[link_name = "..."]`
    /// overrides it, which is what lets a module wrap a libc name without
    /// shadowing its own function of that name.
    std::string cName;
    /// A trailing `...` in the parameter list (a C variadic signature).
    bool isVariadic = false;
    /// `export fn` — the reverse direction: this DEFINITION is
    /// callable from C. It has a body, keeps its own (bare, un-prefixed) name as
    /// the emitted symbol unless #[link_name] says otherwise, and its signature
    /// must be FFI-safe.
    bool isExport = false;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class GlobalVarDef : public ASTNode
{
public:
    bool isMove;
    std::string name;
    SourcePosition namePosition;
    std::optional<std::unique_ptr<TypeNode>> type;
    std::unique_ptr<Expr> initValue;

    /// `#[volatile(0x4002_0000)]` / `#[volatile(sym = "GPIOA")]`: where this
    /// global's storage IS. Exactly one of the two is set for a memory-mapped
    /// global, and such a global has no initializer.
    std::optional<uint64_t> volatileAddr;
    std::string volatileSym;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class CompoundStmt : public Stmt
{
public:
    std::vector<std::unique_ptr<Stmt>> statements;
    std::shared_ptr<Scope> scope;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class IfStmt : public Stmt
{
public:
    std::unique_ptr<Expr> condition;
    std::unique_ptr<Stmt> thenBranch;
    std::optional<std::unique_ptr<Stmt>> elseBranch;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class ReturnStmt : public Stmt
{
public:
    std::optional<std::unique_ptr<Expr>> returnValue;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class BreakStmt : public Stmt
{
public:
    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class ContinueStmt : public Stmt
{
public:
    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class DeclStmt : public Stmt
{
public:
    bool isMutable;
    std::string name;
    SourcePosition namePosition;
    std::optional<std::unique_ptr<TypeNode>> type;
    std::optional<std::unique_ptr<Expr>> initValue;

    /// `let x = <Option/Result expr> else <expr>;`: the FALLBACK
    /// value (or a diverging call) used when the initializer is None/Err. Only an
    /// expression — a block would need block-expressions, which this language
    /// does not have.
    std::optional<std::unique_ptr<Expr>> elseValue;

    Symbol *symbol;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class AssignStmt : public Stmt
{
public:
    std::unique_ptr<Expr> target;
    std::unique_ptr<Expr> value;

    /// The COMPOUND spelling's operator text ("+=", "-=", ...), empty for a
    /// plain `=`. `x op= y` means `x = x op y` with the target
    /// place evaluated ONCE (the MIR lowers it that way); the syntactic form is
    /// kept so the HIR knows which operator to apply.
    std::string compoundOp;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class ExprStmt : public Stmt
{
public:
    std::unique_ptr<Expr> expression;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class ForStmt : public Stmt
{
public:
    /// `for x in move v` — CONSUME the iterable. Without it the loop
    /// borrows a place iterable instead (see HIRBuilder::visit(ForStmt)).
    bool isMove = false;

public:
    std::string loopVar;
    std::unique_ptr<Expr> iterable;
    std::unique_ptr<Stmt> body;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class WhileStmt : public Stmt
{
public:
    std::unique_ptr<Expr> condition;
    std::unique_ptr<Stmt> body;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

/// A match pattern: a unit variant `none`, a payload variant `some(v)`, or the
/// `_` wildcard. First version: bindings are plain names (no nested patterns).
class Pattern : public ASTNode
{
public:
    std::string variantName;
    bool isWildcard = false;
    std::vector<std::string> bindings;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class MatchArm : public ASTNode
{
public:
    std::unique_ptr<Pattern> pattern;
    std::unique_ptr<CompoundStmt> body; // block arm (statement match, void)
    std::unique_ptr<Expr> tailValue;    // expression arm (value match)

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

/// `match <scrutinee> { <pattern> => <arm>, ... }` — an EXPRESSION. An arm body
/// is either a block (statement match, void value) or a tail expression (value
/// match). Used as a statement it is wrapped in an ExprStmt.
class MatchExpr : public Expr
{
public:
    std::unique_ptr<Expr> scrutinee;
    std::vector<std::unique_ptr<MatchArm>> arms;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class LiteralExpr : public Expr
{
public:
    enum class LiteralType
    {
        Int,
        Float,
        String,
        Bool,
        Char
    };

    LiteralType kind;
    std::string value;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class IdentifierExpr : public Expr
{
public:
    std::string name;
    Symbol *symbol;
    std::shared_ptr<Scope> scope;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class ModuleIdentifierExpr : public Expr
{
public:
    std::unique_ptr<ModulePath> modulePath;
    std::string name;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class StructInitExpr : public Expr
{
public:
    std::unique_ptr<TypeNode> structType;
    std::vector<std::pair<std::string, std::unique_ptr<Expr>>> memberInits;
    Symbol *structSymbol;
    std::vector<std::unique_ptr<TypeNode>> genericParams;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class StaticMemberCall : public Expr
{
public:
    std::unique_ptr<TypeNode> classType;
    std::string methodName;
    std::vector<std::unique_ptr<Expr>> arguments;
    std::vector<std::unique_ptr<TypeNode>> genericParams;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

/// Construct an enum variant: `option::some(5)` or a unit `color::red`.
class VariantInitExpr : public Expr
{
public:
    std::unique_ptr<TypeNode> enumType;
    std::string variantName;
    std::vector<std::unique_ptr<Expr>> arguments;
    Symbol *enumSymbol = nullptr;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class MemberFunctionCall : public Expr
{
public:
    std::unique_ptr<Expr> object;
    std::string methodName;
    std::vector<std::unique_ptr<Expr>> arguments;
    const CustomType::Method *method;
    std::vector<std::unique_ptr<TypeNode>> genericParams;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class FunctionCall : public Expr
{
public:
    std::unique_ptr<Expr> function;
    std::vector<std::unique_ptr<Expr>> arguments;
    std::vector<std::unique_ptr<TypeNode>> genericParams;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class MemberAccess : public Expr
{
public:
    std::unique_ptr<Expr> object;
    std::string memberName;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class IndexAccess : public Expr
{
public:
    std::unique_ptr<Expr> object;
    std::unique_ptr<Expr> index;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class ArrayLiteral : public Expr
{
public:
    std::vector<std::unique_ptr<Expr>> elements;

    /**
     * `[v; N]` — the REPEAT form. `elements` then holds exactly the one
     * element expression and `repeatCount` is its compile-time copy count.
     *
     * Semantics (design decision): the element expression is evaluated ONCE
     * and its value is copied N times, so `[f(); 3]` calls `f` a single time
     * (the elements must be Copy, which the semantic analyzer already
     * enforces for every array literal). N must be an integer literal, exactly
     * like the `[T; N]` type; a huge literal is clamped to INT64_MAX by the
     * parser so the size check reports it instead of std::stoll terminating.
     */
    bool isRepeat = false;
    int64_t repeatCount = 0;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class BinaryOp : public Expr
{
public:
    std::unique_ptr<Expr> left;
    std::string op; // "+", "==", "<=" and so on
    std::unique_ptr<Expr> right;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class CastExpr : public Expr
{
public:
    std::unique_ptr<TypeNode> targetType;
    std::unique_ptr<Expr> expression;
    // set by `#[i_know = "..."]` (statement attribute). A marked
    // cast bypasses the integer-narrowing ERROR (still emits a warning).
    bool iKnow = false;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class ParenExpr : public Expr
{
public:
    std::unique_ptr<Expr> expression;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

/// `expr?` — error propagation. The operand must be a `Result<_, E>` value; the
/// expression yields the `Ok` payload and, in the `Err` case, returns `Err(e)`
/// from the enclosing function (which must therefore return a Result with a
/// compatible error type). Parsed as a POSTFIX operator in the member-access
/// chain, so it binds tighter than every binary operator and may be followed by
/// `.field` / `[i]`.
class TryExpr : public Expr
{
public:
    std::unique_ptr<Expr> expression;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

class BorrowExpr : public Expr
{
public:
    std::unique_ptr<Expr> expression;
    bool isMutable;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

/// `*p` — the unary DEREFERENCE expression.
///
/// Only a reference (`&T` / `&mut T`) is dereferenceable; a raw pointer keeps its
/// stdlib-only `__deref`/`__deref_mut` bridge, so `*p` on a `*T` is rejected
/// outside the standard library. It yields a PLACE, not a value: reading it is a
/// Copy read (moving a non-Copy pointee out of a borrow is E3017), and assigning
/// to it writes through the reference (`*out = 1`) and requires `&mut T`.
///
/// Prefix precedence: `*p.f` parses as `*(p.f)` (postfix binds tighter, like
/// Rust), and `*p + 1` as `(*p) + 1`.
class DerefExpr : public Expr
{
public:
    std::unique_ptr<Expr> operand;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};

/// A prefix VALUE operator: `-x`, `!x`, `~x`.
///
/// `+` is deliberately NOT one of these: the parser erases it, so `+x` is just
/// `x`. Prefix operators bind tighter than any binary operator and nest
/// right-associatively (`- -x`, `-*p`), exactly like the dereference above; each
/// prefix counts one level against `--max-depth`.
class UnaryOp : public Expr
{
public:
    /// The operator's source spelling: "-", "!", "~".
    std::string op;
    std::unique_ptr<Expr> operand;

    void accept(ASTVisitor *visitor) override
    {
        visitor->visit(this);
    }
};
