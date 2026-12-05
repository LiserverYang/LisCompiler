#pragma once

struct MIRProgram;

namespace mir
{
enum class VerificationStage
{
    BeforeBorrowCheck,
    AfterMonomorphization
};

/// Check the MIR consumed by the next pass. Malformed IR is a compiler error.
void verify(const MIRProgram &program, VerificationStage stage);
} // namespace mir
