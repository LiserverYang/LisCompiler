/**
 * Copyright 2026, LiserverYang. All rights reserved.
 * MIT License.
 */

#pragma once

#include <iomanip>
#include <iostream>
#include <memory>
#include <optional>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include "Analysiser/Type.hpp"

// Upper bound on `[T; N]` element counts. Keeps an alloca/GEP sane (1M elems of
// i32 = 4 MB) and matches what LLVM accepts without risk of an assertion on
// pathological sizes. The parser rejects literals that don't even fit int64.
constexpr size_t MAX_ARRAY_ELEMENTS = 1 << 20;

template <typename T>
void hash_combine(size_t &seed, T const &v);

namespace std
{
template <>
struct hash<std::vector<std::shared_ptr<Type>>>
{
    size_t operator()(const std::vector<std::shared_ptr<Type>> &vec) const;
};
} // namespace std

struct RefHash
{
    std::size_t operator()(const std::pair<void *, bool> &p) const;
};

struct ArrayHash
{
    std::size_t operator()(const std::pair<void *, size_t> &p) const
    {
        return std::hash<void *>()(p.first) ^ (std::hash<size_t>()(p.second) << 1);
    }
};

struct FuncHash
{
    std::size_t operator()(const std::tuple<std::vector<std::shared_ptr<Type>>, std::vector<std::shared_ptr<Type>>, std::shared_ptr<Type>> &p) const;
};

/// Key for interning SelfType: (trait name, receiver mutability, receiver ref).
/// libstdc++ (MinGW) ships no std::hash<std::tuple>, so this is a plain struct
/// with its own hash, following the RefHash/FuncHash pattern above.
struct SelfKey
{
    std::string name;
    bool isMut = false;
    bool isRef = false;
    bool operator==(const SelfKey &o) const
    {
        return name == o.name && isMut == o.isMut && isRef == o.isRef;
    }
};

struct SelfKeyHash
{
    std::size_t operator()(const SelfKey &k) const
    {
        // Plain std::hash like ArrayHash — hash_combine's definition lives in
        // the .cpp and would not be visible where this inline operator() is
        // instantiated in other translation units.
        std::size_t seed = std::hash<std::string>()(k.name);
        seed ^= (std::hash<bool>()(k.isMut) << 1);
        seed ^= (std::hash<bool>()(k.isRef) << 2);
        return seed;
    }
};

class TypeContext
{
public:
    TypeContext();

    std::shared_ptr<PrimitiveType> getPrimitive(PrimitiveType::PrimKind kind);

    std::shared_ptr<ReferenceType> getReference(std::shared_ptr<Type> base, bool isMutable);
    std::shared_ptr<ReferenceType> getCStr() const
    {
        return cStr;
    }

    /** Get (or create + cache) `*base` / `*mut base` — a raw pointer. */
    std::shared_ptr<PointerType> getPointer(std::shared_ptr<Type> base, bool isMutable);

    /** Get (or create + cache) `[elementType; size]`. */
    std::shared_ptr<ArrayType> getArray(std::shared_ptr<Type> elementType, size_t size);

    std::shared_ptr<CustomType> createCustom(std::string name, std::vector<CustomType::Field> fields);

    /** Create (or return the cached) CustomType with empty fields — a shell
     *  registered so forward/recursive references resolve before fields are set. */
    std::shared_ptr<CustomType> createCustomShell(std::string name);
    std::shared_ptr<CustomType> createGenericCustomShell(std::string name, std::vector<std::shared_ptr<Type>> genericParams);

    std::optional<std::shared_ptr<CustomType>> getCustom(std::string name);

    /**
     * Substitute generic params in `ty` via `subst` (param name → concrete type).
     * Single implementation shared by the semantic analyzer, monomorphization and
     * struct-field instantiation.
     *
     * @param strict  when true, a GenericParam missing from `subst` throws (mono's
     *                fail-fast invariant); when false it passes through unchanged
     *                (sema/type-context callers substitute partial maps).
     */
    std::shared_ptr<Type> substitute(std::shared_ptr<Type> ty,
        const std::unordered_map<std::string, std::shared_ptr<Type>> &subst,
        bool strict = false);

    std::shared_ptr<FunctionType> getFunction(std::vector<std::shared_ptr<Type>> params, std::shared_ptr<Type> returnType);
    /// A C variadic signature: the fixed prefix plus `...`. Interned separately,
    /// so a variadic and a non-variadic function never alias.
    std::shared_ptr<FunctionType> getFunction(std::vector<std::shared_ptr<Type>> params, std::shared_ptr<Type> returnType, bool isVarArg);

    std::shared_ptr<TraitType> createTrait(std::string name, std::vector<TraitType::Method> methods);

    std::optional<std::shared_ptr<TraitType>> getTrait(std::string name);

    std::shared_ptr<SelfType> createSelf(std::string name, bool isMut, bool isRef);

    std::optional<std::shared_ptr<SelfType>> getSelf(const std::string &name, bool isMut, bool isRef);

    std::shared_ptr<FunctionType> getGenericFunction(
        std::vector<std::shared_ptr<GenericParamType>> genericParams,
        std::vector<std::shared_ptr<Type>> params,
        std::shared_ptr<Type> returnType);

    std::shared_ptr<CustomType> createGenericCustom(
        std::string name,
        std::vector<std::shared_ptr<Type>> genericParams,
        std::vector<CustomType::Field> fields);

    std::shared_ptr<TraitType> createGenericTrait(
        std::string name,
        std::vector<std::shared_ptr<Type>> genericParams,
        std::vector<TraitType::Method> methods);

    /** Create an instantiated TraitType (e.g. Iterator<i32>) with use-site args. */
    std::shared_ptr<TraitType> instantiateTrait(
        std::shared_ptr<TraitType> generic,
        std::vector<std::shared_ptr<Type>> args);

    std::shared_ptr<CustomType> instantiateCustom(
        std::shared_ptr<CustomType> generic,
        std::vector<std::shared_ptr<Type>> args);

    /** Re-derive an instantiation's implTrait from its origin (order-independent
     *  conformance; a cache hit may be older than the origin's implTrait). */
    void reSyncImplTrait(CustomType *inst, const std::shared_ptr<CustomType> &generic, const std::unordered_map<std::string, std::shared_ptr<Type>> &subst);

    /** Re-derive an instantiation's FIELDS from its origin (order-independent
     *  layout; an instance created while its origin was still an empty pass-1b
     *  shell keeps empty fields unless re-synced on a cache hit). */
    void reSyncFields(CustomType *inst, const std::shared_ptr<CustomType> &generic, const std::unordered_map<std::string, std::shared_ptr<Type>> &subst);

    const std::unordered_map<std::string, std::shared_ptr<CustomType>> &
    getInstantiatedCustoms() const
    {
        return instantiatedCustoms;
    }

    /** How deeply instantiation may nest before the type is declared to have no
     *  finite form. Instantiating `S<S<T>>` needs S's fields substituted, which
     *  instantiates `S<S<S<T>>>`, and so on: a definition like
     *  `struct S<T> { pub v: S<S<T>> }` expands without end and used to run the
     *  recursion until the stack died (0xC0000005 inside
     *  instantiateCustom <-> substitute). Legitimate nesting (`Option<Result<..>>`)
     *  is a handful of levels, so 32 is far past anything writable by hand. */
    static constexpr size_t kMaxInstantiationDepth = 32;

    /** True once an instantiation was cut off at kMaxInstantiationDepth. TypeContext
     *  has no source positions, so the ANALYZER turns this into a diagnostic. */
    bool hasInstantiationOverflow() const
    {
        return instantiationOverflow_;
    }
    void clearInstantiationOverflow()
    {
        instantiationOverflow_ = false;
    }

    /** Every struct/enum DEFINITION registered so far. The infinite-size check
     *  (HIRSemanticAnalyzer::checkForRecursiveTypes) walks all of them, which
     *  is why this exposes the table itself rather than a lookup. */
    const std::unordered_map<std::string, std::shared_ptr<CustomType>> &
    getCustoms() const
    {
        return customs;
    }

    void printTypeTable() const;

private:
    std::shared_ptr<ReferenceType> cStr;
    std::unordered_map<PrimitiveType::PrimKind, std::shared_ptr<PrimitiveType>> primitives;
    std::unordered_map<std::string, std::shared_ptr<CustomType>> customs;
    // Key = (genericParams, params, returnType). getFunction uses an empty
    // genericParams vector, so a generic and a non-generic function with the
    // same signature never collide (and two generic functions with different
    // generic-param lists don't alias either).
    std::unordered_map<std::tuple<std::vector<std::shared_ptr<Type>>, std::vector<std::shared_ptr<Type>>, std::shared_ptr<Type>>, std::shared_ptr<FunctionType>, FuncHash> functions;
    /// Same key, for `...` signatures (extern "C" declarations).
    std::unordered_map<std::tuple<std::vector<std::shared_ptr<Type>>, std::vector<std::shared_ptr<Type>>, std::shared_ptr<Type>>, std::shared_ptr<FunctionType>, FuncHash> variadicFunctions;
    std::unordered_map<std::pair<void *, bool>, std::shared_ptr<ReferenceType>, RefHash> refCache;
    std::unordered_map<std::pair<void *, bool>, std::shared_ptr<PointerType>, RefHash> ptrCache;
    std::unordered_map<std::string, std::shared_ptr<TraitType>> traits;
    // SelfType is interned by (trait name, isMut, isRef) — the SAME triple
    // SelfType::equals compares. Keying by name alone made a `&self` and a
    // `&mut self` method of one trait share a SelfType, silently dropping the
    // &mut receiver's mutability from borrow checking (P2).
    std::unordered_map<SelfKey, std::shared_ptr<SelfType>, SelfKeyHash> selfs;
    std::unordered_map<std::string, std::shared_ptr<GenericParamType>> gParams;
    std::unordered_map<std::string, std::shared_ptr<CustomType>> instantiatedCustoms;
    std::unordered_map<std::pair<void *, size_t>, std::shared_ptr<ArrayType>, ArrayHash> arrayCache;
    /// Current instantiateCustom() nesting, the sticky overflow flag, and the
    /// serial that keeps placeholder names unique.
    size_t instantiationDepth_ = 0;
    bool instantiationOverflow_ = false;
    size_t overflowSerial_ = 0;
};
