// Регистрирует проходы этого проекта в новом менеджере проходов LLVM. Есть
// два независимых способа сделать их доступными:
//
//  1. По имени, для явных конвейеров:
//         opt -load-pass-plugin=<этот модуль> -passes=string-encrypt
//     (registerPipelineParsingCallback). Это ТОЛЬКО сообщает парсеру имена
//     проходов; ничего не помещается ни в один конвейер по умолчанию.
//
//  2. Автоматически, когда плагин загружается в обычную компиляцию clang:
//         clang -fpass-plugin=<этот модуль> -O2 foo.c
//     (registerOptimizerLastEPCallback). Именно это заставляет `-fpass-plugin`
//     *запускать* обфускацию — без регистрации на точке расширения один лишь
//     `-fpass-plugin` молча ничего не делает, потому что callback парсинга из
//     пункта (1) нигде проходы не вставляет.
//
// Проходы выполняются на OptimizerLast, т.е. после обычного конвейера
// оптимизации, поэтому оптимизатор не может свернуть или упростить обфускацию
// (например, свернуть строку как константу до её шифрования или выпрямить
// фиктивный поток управления) после того, как она применена.
//
// Эта единица трансляции — точка входа плагина: это единственное место,
// которому нужно #include заголовки проходов, и именно её ищет загрузчик
// проходов LLVM (символ `llvmGetPassPluginInfo` ниже). Без такого .cpp модуль,
// собранный только из заголовков проходов, компилируется в непрозрачный
// разделяемый объект, к которому LLVM не может подключиться.
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Passes/PassPlugin.h"
#include "llvm/Passes/OptimizationLevel.h"
#include "llvm/IR/PassManager.h"
#include "llvm/Support/Compiler.h"

#include "Passes/BogusControlFlow.h"
#include "Passes/InstructionSubstitution.h"
#include "Passes/RenameFunctions.h"
#include "Passes/StringConstEncryption.h"
#include <cstdlib>

using namespace llvm;

namespace {

bool parseFunctionPassName(StringRef Name, FunctionPassManager &FPM) {
    if (Name == "bogus-cf") {
        FPM.addPass(obfuscator::BogusControlFlowPass());
        return true;
    }
    if (Name == "instr-subst") {
        FPM.addPass(obfuscator::InstructionSubstitution());
        return true;
    }
    return false;
}

bool parseModulePassName(StringRef Name, ModulePassManager &MPM) {
    if (Name == "rename-functions") {
        MPM.addPass(obfuscator::RenameFunctionsPass());
        return true;
    }
    if (Name == "string-encrypt") {
        MPM.addPass(obfuscator::StringConstEncryption());
        return true;
    }
    return false;
}

// Добавляет полный конвейер обфускации к модульному менеджеру проходов.
// Порядок: сначала шифрование строк (модульный проход, работающий с
// глобалями), затем пофункциональные проходы, обёрнутые в адаптеры.
void addObfuscationPipeline(ModulePassManager &MPM) {
    MPM.addPass(obfuscator::StringConstEncryption());
    MPM.addPass(createModuleToFunctionPassAdaptor(obfuscator::InstructionSubstitution()));
    MPM.addPass(createModuleToFunctionPassAdaptor(obfuscator::BogusControlFlowPass()));
    const char *Rename = std::getenv("OBF_RENAME_FUNCTIONS");
    if (Rename && StringRef(Rename) == "1")
        MPM.addPass(obfuscator::RenameFunctionsPass());
}

void registerCallbacks(PassBuilder &PB) {
    // (1) Делаем проходы доступными по имени для явных строк `-passes=`.
    PB.registerPipelineParsingCallback(
        [](StringRef Name, FunctionPassManager &FPM, ArrayRef<PassBuilder::PipelineElement>) {
            return parseFunctionPassName(Name, FPM);
        });
    PB.registerPipelineParsingCallback(
        [](StringRef Name, ModulePassManager &MPM, ArrayRef<PassBuilder::PipelineElement>) {
            return parseModulePassName(Name, MPM);
        });

    // (2) Запускаем весь конвейер автоматически для `clang -fpass-plugin=...`
    //     (и для запусков `opt`, учитывающих точки расширения). OptimizerLast
    //     срабатывает на любом уровне оптимизации, включая -O0.
    // Обобщённые завершающие параметры сохраняют переносимость между версиями
    // LLVM: callback OptimizerLast имеет тип
    // void(ModulePassManager&, OptimizationLevel) вплоть до LLVM 20, но в
    // LLVM 21 получил третий аргумент ThinOrFullLTOPhase. `auto&&...`
    // соответствует любой сигнатуре, которую ожидает std::function.
    PB.registerOptimizerLastEPCallback(
        [](ModulePassManager &MPM, auto &&...) {
            addObfuscationPipeline(MPM);
        });
}

} // namespace

extern "C" LLVM_ATTRIBUTE_WEAK ::llvm::PassPluginLibraryInfo llvmGetPassPluginInfo() {
    return {LLVM_PLUGIN_API_VERSION, "Obfuscator", LLVM_VERSION_STRING, registerCallbacks};
}
