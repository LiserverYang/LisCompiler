/**
 * Copyright 2026, LiserverYang. All rights reserved.
 * MIT License.
 */

#pragma once

#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

// 前向声明
class TypeContext;
class Symbol;
class TraitType;

// --- 基础类型类 ---
class Type
{
public:
    enum class Kind
    {
        Primitive,
        Custom,
        Reference,
        Function,
        Trait,
        Self,
        GenericParam,
        Array,
        Pointer,
    };

    explicit Type(Kind kind);
    virtual ~Type() = default;

    Kind getKind() const;
    virtual bool equals(const std::shared_ptr<Type> &other) const = 0;
    virtual std::string toString() const = 0;

    /// Equality plus the implicit reference and raw-pointer coercions for a value.
    bool acceptsValueOfType(const std::shared_ptr<Type> &actual) const;

    /// Copy semantics: primitives, raw pointers and SHARED references are Copy;
    /// `&mut T` is NOT (duplicating an exclusive reference would break the very
    /// exclusivity the borrow checker guarantees), and the owned aggregates
    /// (struct / enum / array) are Move. Single source of truth for the former
    /// isCopyType copies (sema / MIRBuilder / codegen).
    ///
    /// Defined in Type.cpp: deciding this needs ReferenceType::isMutableRef(),
    /// and ReferenceType is only complete there.
    bool isCopyable() const;

    /// True for the NON-OWNING indirections (`&T`/`&mut T`/`*T`/`*mut T`).
    /// Their storage is an address the holder does not own: it must never be
    /// dropped, and it is never the reason a value needs drop glue. This is
    /// deliberately NOT the same as isCopyable(): `&mut T` is not Copy
    /// (duplicating it would break exclusivity) yet still owns nothing.
    bool isPointerLike() const
    {
        return kind == Kind::Reference || kind == Kind::Pointer;
    }

    /// True when dropping a value of this type must run destructor logic — the
    /// owned aggregates (struct / enum / array). Primitives and raw pointers
    /// copy, references borrow: nothing to release for any of them.
    bool needsDrop() const
    {
        return !isCopyable() && !isPointerLike();
    }

    /// True if this type's implTrait contains a trait named `name` (e.g. "Drop").
    bool implementsTrait(const std::string &name) const;

    std::vector<std::shared_ptr<TraitType>> implTrait;

private:
    Kind kind;
};

// --- 1. 原始类型 ---
class PrimitiveType : public Type
{
public:
    enum class PrimKind
    {
        I8 = 0,
        I16,
        I32,
        I64,
        F32,
        F64,
        BOOL,
        CHAR,
        VOID,
        /// The uninhabited type: no value of it can ever exist. It is the return
        /// type of a diverging call (`panic("...")`), which never returns to its
        /// caller. Because it has no values, it is compatible with EVERY
        /// expected type (see typesCompatible in HIRSemanticAnalyzer.cpp) — that
        /// is what lets `ret panic("x")` satisfy an `-> i32` signature and a
        /// `None => panic("x")` arm sit next to a `Some(v) => v` arm.
        ///
        /// Appended AFTER VOID deliberately: integerBitWidth() states widths
        /// explicitly (P4) so no cast/narrowing logic depends on this ordering.
        NEVER
    };

    explicit PrimitiveType(PrimKind pk);
    PrimKind getPrimKind() const;
    bool equals(const std::shared_ptr<Type> &other) const override;
    bool isFloat() const;
    bool isInteger() const;

    /// Bit width of the integer kinds (i8=8 ... i64=64), or 0 for non-integers.
    /// Explicit width comparison for the cast-narrowing check — it must NOT rely
    /// on the PrimKind enum's declaration order (an insert/reorder would silently
    /// change which casts are considered narrowing).
    int integerBitWidth() const;

    std::string toString() const override;
    static PrimKind getKind(std::string str);

private:
    PrimKind primKind;
};

// --- 2. 引用类型 ---
class ReferenceType : public Type
{
public:
    ReferenceType(std::shared_ptr<Type> base, bool isMutable, bool isCStr = false);
    std::shared_ptr<Type> getBaseType() const;
    bool isMutableRef() const;
    bool isCStr() const
    {
        return cString;
    }
    bool equals(const std::shared_ptr<Type> &other) const override;
    std::string toString() const override;

private:
    std::shared_ptr<Type> baseType;
    bool isMutable;
    bool cString;
};

// --- 2a. 裸指针类型 *T / *mut T ---
// The type of an explicit heap buffer. Unlike `&T`/`&mut T` it is NOT a
// borrow: the borrow checker does not track it, it carries no lifetime, and it
// is Copy even when mutable (duplicating a raw pointer is exactly what makes it
// "raw"). It is also not bounds-checked — `p[i]` is C pointer arithmetic, and
// is therefore only legal inside the standard library, where the heap lives and
// where the invariants are audited. `*mut T` coerces to `*T` implicitly; the
// reverse needs the stdlib-only builtin `__deref`/`__deref_mut`.
class PointerType : public Type
{
public:
    PointerType(std::shared_ptr<Type> base, bool isMutable);
    std::shared_ptr<Type> getBaseType() const;
    bool isMutablePtr() const;
    bool equals(const std::shared_ptr<Type> &other) const override;
    std::string toString() const override;

private:
    std::shared_ptr<Type> baseType;
    bool isMutable;
};

// --- 2b. 数组类型 [T; N] ---
// A fixed-size array of `size` elements of `elementType`. Arrays are ALWAYS
// Move (never Copy), even when the element is Copy — this keeps single
// ownership of element references (`[&mut i8; 4]` cannot be copied into two
// owners). v1 restricts elements to Copy types (no element drop glue).
class ArrayType : public Type
{
public:
    ArrayType(std::shared_ptr<Type> elementType, size_t size);
    const std::shared_ptr<Type> &getElementType() const;
    size_t getSize() const;
    bool equals(const std::shared_ptr<Type> &other) const override;
    std::string toString() const override;

private:
    std::shared_ptr<Type> elementType;
    size_t size;
};

// --- 3. 自定义类型 ---
class CustomType : public Type
{
public:
    struct Field
    {
        std::string name;
        std::shared_ptr<Type> type;
        /// Field VISIBILITY (`pub`). A private field is only accessible inside a
        /// non-static method of the declaring type (see the sema's member-access
        /// check) — that is what lets a stdlib type keep an invariant such as
        /// String's `len`/cap`/`data` triple consistent. Method PARAMETERS reuse
        /// this struct and are always public.
        bool isPublic = false;
        bool operator==(const Field &other) const;
        bool operator==(const std::string &other) const;
    };

    struct Method
    {
        std::string name;
        std::string traitName;
        std::vector<Field> params;
        std::shared_ptr<Type> returnType;
        bool isStatic;
        bool isTraitImpl;
    };

    /// One variant of an ENUM (`some(T)` / unit `none`). Empty `payloadTypes`
    /// means a unit variant. A plain struct has an empty `variants` vector.
    struct EnumVariantInfo
    {
        std::string name;
        std::vector<std::shared_ptr<Type>> payloadTypes;
    };

public:
    CustomType(std::string name, std::vector<Field> fields);
    CustomType(std::string name,
        std::vector<std::shared_ptr<Type>> genericParams,
        std::vector<Field> fields);

    const std::string &getName() const;
    /** For an instantiation, the origin definition's name (e.g. "Range" for
     *  "Range$i32"); for a definition, its own name. Method symbols are
     *  registered under the origin's name. */
    const std::string &getOriginName() const;
    const std::vector<Field> &getFields() const;
    const std::vector<Method> &getMethods() const;
    /** Add or REFRESH the type's methods BY NAME: a method that already exists is
     *  replaced in place, a new name is appended. The impl pre-pass attaches
     *  best-effort signatures before any body is analyzed, and the full pass then
     *  upserts the authoritative ones — appending there would leave both copies
     *  and the method lookup would keep finding the stale one. Always lands on
     *  the generic origin, like every other method mutation. */
    void upsertMethods(std::vector<Method> methods);
    bool equals(const std::shared_ptr<Type> &other) const override;
    std::string toString() const override;

    // --- generics ---
    bool isGeneric() const
    {
        return !genericParams.empty() && genericArgs.empty();
    }
    bool isInstantiated() const
    {
        return !genericArgs.empty();
    }
    const std::vector<std::shared_ptr<Type>> &getGenericParams() const
    {
        return genericParams;
    }
    const std::vector<std::shared_ptr<Type>> &getGenericArgs() const
    {
        return genericArgs;
    }
    void setGenericArgs(std::vector<std::shared_ptr<Type>> args)
    {
        genericArgs = std::move(args);
    }
    void setFields(std::vector<Field> f)
    {
        fields = std::move(f);
    }

    /// #[repr(C)]: this struct's layout is the C one, so it may be
    /// passed to/from C BY VALUE (the FFI whitelist checks this flag). Structs
    /// without it are still usable across the boundary -- behind a pointer, as an
    /// opaque handle.
    void setCRepr(bool v)
    {
        cRepr = v;
    }
    bool isCRepr() const
    {
        return cRepr;
    }

    /// #[volatile]: every access through this type is a volatile one. The flag lives
    /// on the TYPE, not on the global that holds it, so an access through a
    /// reference, a method receiver or a parameter stays volatile -- which is the
    /// only way `impl GpioRegs { fn set_high(self: &mut Self) { self.bsrr = ... } }`
    /// can be correct.
    void setVolatile(bool v)
    {
        volatileType = v;
    }
    bool isVolatile() const
    {
        return volatileType;
    }

    /// #[repr(C, packed)]: the C layout with no padding at all. The LLVM struct is
    /// emitted packed, which is what a C side using #pragma pack(1) sees; such a
    /// struct is pointer-only across the FFI boundary (an unaligned field must not
    /// be passed by value).
    void setPacked(bool v)
    {
        packed = v;
    }
    bool isPacked() const
    {
        return packed;
    }

    // --- enums (tagged unions) ---
    /// An enum is a CustomType whose `variants` is non-empty and whose fields are
    /// the synthetic `{ __tag, <variant>_<idx> ... }` fat layout. A struct has an
    /// empty `variants`. The variant's discriminant is its index here.
    bool isEnum() const
    {
        return !variants.empty();
    }
    const std::vector<EnumVariantInfo> &getVariants() const
    {
        return variants;
    }
    void setVariants(std::vector<EnumVariantInfo> v)
    {
        variants = std::move(v);
    }

    // For instantiations: points to the generic definition.
    // Methods always live on the origin; instantiations look them up there.
    std::shared_ptr<CustomType> genericOrigin;

private:
    std::string name;
    std::vector<Field> fields;
    std::vector<Method> methods;
    std::vector<std::shared_ptr<Type>> genericParams;
    std::vector<std::shared_ptr<Type>> genericArgs;
    std::vector<EnumVariantInfo> variants;
    bool cRepr = false;
    bool packed = false;
    bool volatileType = false;
};

// --- 4. 函数类型 ---
class FunctionType : public Type
{
public:
    FunctionType(std::vector<std::shared_ptr<Type>> params,
        std::shared_ptr<Type> returnType);
    FunctionType(std::vector<std::shared_ptr<Type>> genericParams,
        std::vector<std::shared_ptr<Type>> params,
        std::shared_ptr<Type> returnType);
    /// A C VARIADIC signature (`extern "C" fn printf(fmt: &i8, ...)`): the
    /// declared parameters are a fixed prefix, the call site may pass more.
    FunctionType(std::vector<std::shared_ptr<Type>> genericParams,
        std::vector<std::shared_ptr<Type>> params,
        std::shared_ptr<Type> returnType,
        bool isVarArg);

    bool isGeneric() const;
    /// `...` at the end of the parameter list (only extern declarations have it).
    bool isVarArg() const;
    const std::vector<std::shared_ptr<Type>> &getParams() const;
    const std::vector<std::shared_ptr<Type>> &getGenericParams() const;
    const std::shared_ptr<Type> &getReturnType() const;
    bool equals(const std::shared_ptr<Type> &other) const override;
    std::string toString() const override;

private:
    std::vector<std::shared_ptr<Type>> params;
    std::shared_ptr<Type> returnType;
    std::vector<std::shared_ptr<Type>> genericParams;
    bool varArg = false;
};

// --- 5. Trait 类型 ---
class TraitType : public Type
{
public:
    using Method = CustomType::Method;
    TraitType(std::string name, std::vector<Method> methods);
    TraitType(std::string name, std::vector<std::shared_ptr<Type>> genericParams, std::vector<Method> methods);
    const std::string &getName() const;
    const std::vector<std::shared_ptr<Type>> &getGenericParams() const;
    void setGenericArgs(std::vector<std::shared_ptr<Type>> args);
    const std::vector<std::shared_ptr<Type>> &getGenericArgs() const;
    const std::vector<Method> &getMethods() const;
    std::optional<Method> findMethod(const std::string &methodName) const;
    bool equals(const std::shared_ptr<Type> &other) const override;
    std::string toString() const override;

private:
    std::string name;
    std::vector<std::shared_ptr<Type>> genericParams; // declaration params (Iterator<T> -> [T])
    std::vector<std::shared_ptr<Type>> genericArgs;   // use-site args (Iterator<i32> -> [i32])
    std::vector<Method> methods;
};

// --- 6. Self 类型 ---
class SelfType : public Type
{
public:
    SelfType(const std::string &trait_name, bool isMut, bool isRef);
    const std::string &getTraitName() const;
    bool isMutable() const;
    bool isReference();
    bool equals(const std::shared_ptr<Type> &other) const override;
    std::string toString() const override;

private:
    std::string trait_name;
    bool isMut;
    bool isRef;
};

// --- 7. 泛型参数类型 ---
class GenericParamType : public Type
{
public:
    explicit GenericParamType(std::string paramName);
    const std::string &getParamName() const;
    const std::vector<std::shared_ptr<TraitType>> &getConstraints() const;
    void updateContraints(std::vector<std::shared_ptr<TraitType>> constraints);
    bool equals(const std::shared_ptr<Type> &other) const override;
    std::string toString() const override;

private:
    std::string paramName;
    std::vector<std::shared_ptr<TraitType>> constraints;
};
