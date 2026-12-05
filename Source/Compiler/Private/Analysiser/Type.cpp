/**
 * Copyright 2026, LiserverYang. All rights reserved.
 * MIT License.
 */

#include "Analysiser/Type.hpp"

#include "Core/ModuleUtils.hpp"
#include <algorithm>

#include <cassert>
#include <unordered_map>

namespace detail
{
template <typename T, typename... Args>
bool is_one_of(const T &value, const Args &...args)
{
    return ((value == args) || ...);
}
} // namespace detail

// ========================= Type =========================
Type::Type(Kind kind) : kind(kind) {}

bool Type::acceptsValueOfType(const std::shared_ptr<Type> &actual) const
{
    if (!actual)
        return false;
    if (equals(actual))
        return true;

    const auto *ref = dynamic_cast<const ReferenceType *>(actual.get());
    if (const auto *expected = dynamic_cast<const ReferenceType *>(this))
        return ref && !expected->isCStr() && !expected->isMutableRef() && (ref->isMutableRef() || ref->isCStr()) && expected->getBaseType()->equals(ref->getBaseType());

    if (const auto *expected = dynamic_cast<const PointerType *>(this))
    {
        // A borrow can decay to a raw pointer, preserving or dropping mutability.
        if (ref)
            return (ref->isMutableRef() || !expected->isMutablePtr()) && expected->getBaseType()->equals(ref->getBaseType());
        const auto *ptr = dynamic_cast<const PointerType *>(actual.get());
        return ptr && ptr->isMutablePtr() && !expected->isMutablePtr() && expected->getBaseType()->equals(ptr->getBaseType());
    }
    return false;
}

bool Type::isCopyable() const
{
    // A GENERIC PARAMETER is Copy only when its bounds say so (`T: Copy`).
    // Without this branch a generic body could not read a T-typed field at all:
    // every such read was classified as a MOVE, so `ret self.v` inside
    // `fn get(self: &Box) -> T` was rejected with E3017 ("cannot move out of
    // self.v: it is behind the reference") — which made container methods like
    // Vec::pop unrepresentable. updateContraints() mirrors the bounds into
    // implTrait, so implementsTrait() sees them.
    if (kind == Kind::GenericParam)
        return implementsTrait("Copy");

    // A USER TYPE becomes Copy by SAYING SO: `impl Copy for P {}`.
    // The marker was documented from the start but had no effect — isCopyable()
    // ignored implTrait for a CustomType, so the impl did nothing: a struct was
    // always Move, and `[P; N]` was rejected ("array element type ... must be
    // Copy"). Wiring it up is what makes a plain-data struct behave like the
    // primitive it is made of:
    //
    //     struct C { pub re: f64, pub im: f64 }   impl Copy for C {}
    //     let a: [C; 4] = ...;   let b = a[0];   let c = a[0];   // both fine
    //     f(x, y);               f(x, z);                        // no move
    //
    // visit(HIRImpl) enforces the two invariants that keep it sound: every field
    // must itself be Copy, and the type must not implement Drop.
    if (kind == Kind::Custom)
        return implementsTrait("Copy");

    // `&mut T` is deliberately NOT Copy: two live copies of an exclusive
    // reference would both claim unique access to the referent. It is still
    // non-owning (see isPointerLike), so it never needs drop glue — that is what
    // needsDrop() is for.
    return kind == Kind::Primitive || kind == Kind::Pointer
           || (kind == Kind::Reference
               && !static_cast<const ReferenceType *>(this)->isMutableRef());
}

bool Type::implementsTrait(const std::string &name) const
{
    // Compare BARE trait names: implTrait entries carry the trait's module
    // prefix (e.g. "math$Numeric"), while callers query by the language-level
    // name ("Numeric"). displayName strips the module prefix; a generic-trait
    // instantiation ("Iterator$i32") would strip wrongly, but those never
    // collide with the fixed names queried here (Drop/Numeric/operator traits).
    for (const auto &t : implTrait)
        if (displayName(t->getName()) == name) return true;
    return false;
}

Type::Kind Type::getKind() const
{
    return kind;
}

// ========================= PrimitiveType =========================
PrimitiveType::PrimitiveType(PrimKind pk) : Type(Kind::Primitive), primKind(pk) {}

PrimitiveType::PrimKind PrimitiveType::getPrimKind() const
{
    return primKind;
}

bool PrimitiveType::equals(const std::shared_ptr<Type> &other) const
{
    if (other->getKind() != Kind::Primitive) return false;
    auto pt = std::static_pointer_cast<PrimitiveType>(other);
    return pt->primKind == primKind;
}

bool PrimitiveType::isFloat() const
{
    return detail::is_one_of(primKind, PrimKind::F32, PrimKind::F64);
}

bool PrimitiveType::isInteger() const
{
    return detail::is_one_of(primKind, PrimKind::I8, PrimKind::I16, PrimKind::I32, PrimKind::I64);
}

int PrimitiveType::integerBitWidth() const
{
    switch (primKind)
    {
    case PrimKind::I8: return 8;
    case PrimKind::I16: return 16;
    case PrimKind::I32: return 32;
    case PrimKind::I64: return 64;
    default: return 0; // not an integer kind
    }
}

std::string PrimitiveType::toString() const
{
    switch (primKind)
    {
    case PrimKind::I8: return "int8";
    case PrimKind::I16: return "int16";
    case PrimKind::I32: return "int32";
    case PrimKind::I64: return "int64";
    case PrimKind::F32: return "float32";
    case PrimKind::F64: return "float64";
    case PrimKind::BOOL: return "bool";
    case PrimKind::CHAR: return "char";
    case PrimKind::VOID: return "void";
    case PrimKind::NEVER: return "never";
    default: return "unknown";
    }
}

PrimitiveType::PrimKind PrimitiveType::getKind(std::string str)
{
    if (str == "i8") return PrimKind::I8;
    if (str == "i16") return PrimKind::I16;
    if (str == "i32") return PrimKind::I32;
    if (str == "i64") return PrimKind::I64;
    if (str == "f32") return PrimKind::F32;
    if (str == "f64") return PrimKind::F64;
    if (str == "bool") return PrimKind::BOOL;
    if (str == "char") return PrimKind::CHAR;
    if (str == "never") return PrimKind::NEVER;
    return PrimKind::VOID;
}

// ========================= ReferenceType =========================
ReferenceType::ReferenceType(std::shared_ptr<Type> base, bool isMutable, bool isCStr)
    : Type(Kind::Reference), baseType(std::move(base)), isMutable(isMutable), cString(isCStr) {}

std::shared_ptr<Type> ReferenceType::getBaseType() const
{
    return baseType;
}

bool ReferenceType::isMutableRef() const
{
    return isMutable;
}

bool ReferenceType::equals(const std::shared_ptr<Type> &other) const
{
    if (other->getKind() != Kind::Reference) return false;
    auto rt = std::static_pointer_cast<ReferenceType>(other);
    return rt->cString == cString && rt->isMutable == isMutable && rt->baseType->equals(baseType);
}

std::string ReferenceType::toString() const
{
    if (cString) return "CStr";
    return (isMutable ? "&mut " : "&") + baseType->toString();
}

// ========================= PointerType =========================
PointerType::PointerType(std::shared_ptr<Type> base, bool isMutable)
    : Type(Kind::Pointer), baseType(std::move(base)), isMutable(isMutable) {}

std::shared_ptr<Type> PointerType::getBaseType() const
{
    return baseType;
}

bool PointerType::isMutablePtr() const
{
    return isMutable;
}

bool PointerType::equals(const std::shared_ptr<Type> &other) const
{
    if (other->getKind() != Kind::Pointer) return false;
    auto pt = std::static_pointer_cast<PointerType>(other);
    return pt->isMutable == isMutable && pt->baseType->equals(baseType);
}

std::string PointerType::toString() const
{
    return (isMutable ? "*mut " : "*") + baseType->toString();
}

// ========================= ArrayType =========================
ArrayType::ArrayType(std::shared_ptr<Type> elementType, size_t size)
    : Type(Kind::Array), elementType(std::move(elementType)), size(size) {}

const std::shared_ptr<Type> &ArrayType::getElementType() const
{
    return elementType;
}

size_t ArrayType::getSize() const
{
    return size;
}

bool ArrayType::equals(const std::shared_ptr<Type> &other) const
{
    if (other->getKind() != Kind::Array) return false;
    auto at = std::static_pointer_cast<ArrayType>(other);
    return at->size == size && at->elementType->equals(elementType);
}

std::string ArrayType::toString() const
{
    return "[" + elementType->toString() + "; " + std::to_string(size) + "]";
}

// ========================= CustomType =========================
CustomType::CustomType(std::string name, std::vector<Field> fields)
    : Type(Kind::Custom), name(std::move(name)), fields(std::move(fields)) {}

CustomType::CustomType(std::string name,
    std::vector<std::shared_ptr<Type>> genericParams,
    std::vector<Field> fields)
    : Type(Kind::Custom),
      name(std::move(name)),
      fields(std::move(fields)),
      genericParams(std::move(genericParams)) {}

const std::string &CustomType::getName() const
{
    return name;
}

const std::string &CustomType::getOriginName() const
{
    return genericOrigin ? genericOrigin->getName() : name;
}
const std::vector<CustomType::Field> &CustomType::getFields() const
{
    return fields;
}

const std::vector<CustomType::Method> &CustomType::getMethods() const
{
    // Instantiations share the origin's method list.
    if (!genericArgs.empty() && genericOrigin)
        return genericOrigin->getMethods();
    return methods;
}

void CustomType::upsertMethods(std::vector<Method> methods)
{
    // Methods always go on the origin.
    if (!genericArgs.empty() && genericOrigin)
    {
        genericOrigin->upsertMethods(std::move(methods));
        return;
    }
    // Replace by NAME, never blindly append: the same method is registered
    // twice on purpose (best-effort signature from the impl pre-pass, then the
    // authoritative one from the full pass).
    for (auto &m : methods)
    {
        auto existing = std::find_if(this->methods.begin(), this->methods.end(), [&](const Method &candidate)
            { return candidate.name == m.name; });
        if (existing != this->methods.end())
            *existing = std::move(m);
        else
            this->methods.push_back(std::move(m));
    }
}

bool CustomType::equals(const std::shared_ptr<Type> &other) const
{
    if (other->getKind() != Kind::Custom) return false;
    auto ct = std::static_pointer_cast<CustomType>(other);
    if (name != ct->name)
    {
        // A generic DEFINITION and the same type instantiated with its OWN
        // parameters are the same type. Inside `impl Vec`, `self` carries the
        // definition (`vec$Vec`) while a field spelled `&Vec<T>` is the
        // instantiation (`vec$Vec$T`, mangled); comparing by name alone rejected
        // handing one over where the other is expected (a struct field, a return
        // value, an argument). Only a parameter-for-parameter match counts, so
        // `Vec` and `Vec<i32>` stay different types.
        const CustomType *def = nullptr;
        const CustomType *inst = nullptr;
        if (genericArgs.empty() && !genericParams.empty())
        {
            def = this;
            inst = ct.get();
        }
        else if (ct->genericArgs.empty() && !ct->genericParams.empty())
        {
            def = ct.get();
            inst = this;
        }
        if (!def || !inst) return false;
        if (def->name != inst->getOriginName()) return false;
        if (def->genericParams.size() != inst->genericArgs.size()) return false;
        for (size_t i = 0; i < def->genericParams.size(); ++i)
        {
            auto gp = std::dynamic_pointer_cast<GenericParamType>(def->genericParams[i]);
            auto arg = std::dynamic_pointer_cast<GenericParamType>(inst->genericArgs[i]);
            if (!gp || !arg || gp->getParamName() != arg->getParamName()) return false;
        }
        return true;
    }
    if (genericArgs.size() != ct->genericArgs.size()) return false;
    for (size_t i = 0; i < genericArgs.size(); ++i)
        if (!genericArgs[i]->equals(ct->genericArgs[i])) return false;
    // For non-instantiated forms, name equality is sufficient (nominal).
    return true;
}

std::string CustomType::toString() const
{
    // For instantiations, `name` is already mangled (e.g. "Box$i32").
    // For generic definitions, show Name<T, U>.
    if (genericArgs.empty() && !genericParams.empty())
    {
        std::string s = name + "<";
        for (size_t i = 0; i < genericParams.size(); ++i)
        {
            s += genericParams[i]->toString();
            if (i + 1 != genericParams.size()) s += ", ";
        }
        return s + ">";
    }
    return name;
}

bool CustomType::Field::operator==(const std::string &other) const
{
    return name == other;
}

bool CustomType::Field::operator==(const CustomType::Field &other) const
{
    return name == other.name;
}

// ========================= FunctionType =========================
FunctionType::FunctionType(std::vector<std::shared_ptr<Type>> params,
    std::shared_ptr<Type> returnType)
    : FunctionType({}, std::move(params), std::move(returnType)) {}

FunctionType::FunctionType(std::vector<std::shared_ptr<Type>> genericParams,
    std::vector<std::shared_ptr<Type>> params,
    std::shared_ptr<Type> returnType)
    : FunctionType(std::move(genericParams), std::move(params), std::move(returnType), /*isVarArg=*/false) {}

FunctionType::FunctionType(std::vector<std::shared_ptr<Type>> genericParams,
    std::vector<std::shared_ptr<Type>> params,
    std::shared_ptr<Type> returnType,
    bool isVarArg)
    : Type(Kind::Function),
      genericParams(std::move(genericParams)),
      params(std::move(params)),
      returnType(std::move(returnType)),
      varArg(isVarArg) {}

bool FunctionType::isGeneric() const
{
    return !genericParams.empty();
}

bool FunctionType::isVarArg() const
{
    return varArg;
}

const std::vector<std::shared_ptr<Type>> &FunctionType::getParams() const
{
    return params;
}

const std::vector<std::shared_ptr<Type>> &FunctionType::getGenericParams() const
{
    return genericParams;
}

const std::shared_ptr<Type> &FunctionType::getReturnType() const
{
    return returnType;
}

bool FunctionType::equals(const std::shared_ptr<Type> &other) const
{
    if (this == other.get()) return true;
    if (other->getKind() != Kind::Function) return false;
    const auto &ft = static_cast<const FunctionType *>(other.get());
    return genericParams == ft->genericParams
           && params == ft->params
           && returnType->equals(ft->returnType)
           && varArg == ft->varArg;
}

std::string FunctionType::toString() const
{
    std::string str = "fn";
    if (isGeneric())
    {
        str += "<";
        for (size_t i = 0; i < genericParams.size(); ++i)
        {
            str += genericParams[i]->toString();
            if (i != genericParams.size() - 1) str += ", ";
        }
        str += ">";
    }
    str += "(";
    for (size_t i = 0; i < params.size(); ++i)
    {
        str += params[i]->toString();
        if (i != params.size() - 1) str += ", ";
    }
    // A variadic signature reads as C does: the fixed prefix, then "...".
    if (varArg)
    {
        if (!params.empty()) str += ", ";
        str += "...";
    }
    str += ") -> " + returnType->toString();
    return str;
}

// ========================= TraitType =========================
TraitType::TraitType(std::string name, std::vector<Method> methods)
    : Type(Kind::Trait), name(std::move(name)), methods(std::move(methods)) {}

TraitType::TraitType(std::string name, std::vector<std::shared_ptr<Type>> genericParams, std::vector<Method> methods)
    : Type(Kind::Trait), name(std::move(name)), genericParams(std::move(genericParams)), methods(std::move(methods)) {}

const std::string &TraitType::getName() const
{
    return name;
}

const std::vector<std::shared_ptr<Type>> &TraitType::getGenericParams() const
{
    return genericParams;
}

void TraitType::setGenericArgs(std::vector<std::shared_ptr<Type>> args)
{
    genericArgs = std::move(args);
}

const std::vector<std::shared_ptr<Type>> &TraitType::getGenericArgs() const
{
    return genericArgs;
}

const std::vector<TraitType::Method> &TraitType::getMethods() const
{
    return methods;
}

std::optional<TraitType::Method> TraitType::findMethod(const std::string &methodName) const
{
    for (const auto &method : methods)
        if (method.name == methodName)
            return method;
    return std::nullopt;
}

bool TraitType::equals(const std::shared_ptr<Type> &other) const
{
    if (other->getKind() != Kind::Trait) return false;
    auto tt = std::static_pointer_cast<TraitType>(other);
    if (tt->name != name) return false;
    if (tt->genericArgs.size() != genericArgs.size()) return false;
    for (size_t i = 0; i < genericArgs.size(); ++i)
        if (!genericArgs[i]->equals(tt->genericArgs[i]))
            return false;
    return true;
}

std::string TraitType::toString() const
{
    std::string str = "trait " + name + " { ";
    for (size_t i = 0; i < methods.size(); ++i)
    {
        const auto &method = methods[i];
        str += method.name + "(";
        for (size_t j = 0; j < method.params.size(); ++j)
        {
            str += method.params[j].type->toString();
            if (j != method.params.size() - 1) str += ", ";
        }
        str += ") -> " + method.returnType->toString();
        if (i != methods.size() - 1) str += ", ";
    }
    str += " }";
    return str;
}

// ========================= SelfType =========================
SelfType::SelfType(const std::string &trait_name, bool isMut, bool isRef)
    : Type(Kind::Self), trait_name(trait_name), isMut(isMut), isRef(isRef) {}

const std::string &SelfType::getTraitName() const
{
    return trait_name;
}

bool SelfType::isMutable() const
{
    return isMut;
}

bool SelfType::isReference()
{
    return isRef;
}

bool SelfType::equals(const std::shared_ptr<Type> &other) const
{
    if (!other) return false;
    auto other_self = std::dynamic_pointer_cast<SelfType>(other);
    if (!other_self) return false;
    return trait_name == other_self->trait_name
           && isMut == other_self->isMut
           && isRef == other_self->isRef;
}

std::string SelfType::toString() const
{
    return "self<" + trait_name + ">";
}

// ========================= GenericParamType =========================
GenericParamType::GenericParamType(std::string paramName)
    : Type(Kind::GenericParam), paramName(std::move(paramName)) {}

const std::string &GenericParamType::getParamName() const
{
    return paramName;
}

const std::vector<std::shared_ptr<TraitType>> &GenericParamType::getConstraints() const
{
    return constraints;
}

void GenericParamType::updateContraints(std::vector<std::shared_ptr<TraitType>> constraints)
{
    this->constraints = std::move(constraints);

    // P7: implTrait is the trait bounds this generic param carries (inherited
    // from Type). buildStructType/buildEnumType call this on the SAME generic
    // param twice (pass-1b pre-registration + pass-2 full analysis), so without
    // a clear the bounds were appended again → duplicate entries (non-idempotent
    // state update). `constraints` above is a plain overwrite (no duplicate).
    this->implTrait.clear();
    for (auto &it : this->constraints)
    {
        this->implTrait.push_back(it);
    }
}

bool GenericParamType::equals(const std::shared_ptr<Type> &other) const
{
    if (other->getKind() != Kind::GenericParam) return false;
    auto gp = std::static_pointer_cast<GenericParamType>(other);
    return gp->paramName == paramName;
}

std::string GenericParamType::toString() const
{
    return paramName;
}
