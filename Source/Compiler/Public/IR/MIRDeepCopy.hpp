/**
 * Copyright 2026, LiserverYang. All rights reserved.
 * MIT License,
 */

#pragma once

#include "IR/MIR.hpp"

#include <memory>

namespace mir::deep_copy
{
// MIR nodes own their children by value (vectors, variants and optionals).
// Copying a function duplicates all mutable IR, including source spans and
// lowering flags. Interned types and the source buffer stay shared: a pass
// substitutes type handles in the copy, never mutates the shared types.
inline MIRFunction copy(const MIRFunction &function)
{
    return function;
}

// The function table is the only owning indirection in a program.
inline MIRProgram copy_program(const MIRProgram &program)
{
    MIRProgram result;
    result.globals = program.globals;
    result.functions.reserve(program.functions.size());
    for (const auto &function : program.functions)
        result.functions.push_back(function ? std::make_shared<MIRFunction>(*function) : nullptr);
    return result;
}
} // namespace mir::deep_copy
