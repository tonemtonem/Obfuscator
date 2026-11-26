#ifndef OBFUSCATOR_CRYPTOUTILS_H
#define OBFUSCATOR_CRYPTOUTILS_H
#include "llvm/ADT/StringRef.h"
#include <vector>
#include <cstdint>
#include <random>
#include <array>
#include <limits>

namespace obfuscator {

    // Дополнение для блоков <8 байт, для шифрования XTEA.
    std::vector<uint8_t> padToBlockSize(llvm::StringRef Data, size_t BlockSize = 8);

    // Только на стороне хоста. Используется во время работы прохода, чтобы
    // зашифровать байты строкового литерала, прежде чем они будут записаны в
    // бинарный файл как глобальная константа. У этой функции нет IR-эквивалента,
    // и он не нужен: шифрование происходит один раз, во время компиляции, на
    // хосте.
    void xteaEncrypt(uint32_t v[2], const uint32_t key[4]);

    std::array<uint32_t, 4> generateRandomKey();

}

#endif // OBFUSCATOR_CRYPTOUTILS_H