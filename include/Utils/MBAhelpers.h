#ifndef OBFUSCATOR_MBAHELPERS_H
#define OBFUSCATOR_MBAHELPERS_H
#include "llvm/IR/IRBuilder.h"
namespace obfuscator {
    // Раскрывает X * C (для малой константы C) в C-1 повторных сложений.
    llvm::Value *expandMulLinear(llvm::IRBuilder<> &B, llvm::Value *X, uint64_t C);
}
#endif //OBFUSCATOR_MBAHELPERS_H

