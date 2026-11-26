#ifndef OBFUSCATOR_COMMANDLINE_H
#define OBFUSCATOR_COMMANDLINE_H
#include "llvm/Support/CommandLine.h"

// Параметры командной строки, общие для всех проходов этого плагина.
//

namespace obfuscator {

    // Вероятность замены `add`/`sub` на переписывание через отрицание
    // (a + b -> a - (-b), a - b -> a + (-b)) в проходе InstructionSubstitution.
    extern llvm::cl::opt<int> AddSubProb;

    // Вероятность замены `add`/`sub` на смешанную булево-арифметическую (MBA)
    // форму.
    extern llvm::cl::opt<int> AddMbaProb;

    // Вероятность применения фиктивного потока управления к каждому
    // подходящему базовому блоку в проходе BogusControlFlow.
    extern llvm::cl::opt<int> ObfuscationProbability;

}

#endif // OBFUSCATOR_COMMANDLINE_H