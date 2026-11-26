#ifndef OBFUSCATOR_BOGUSCONTROLFLOW_H
#define OBFUSCATOR_BOGUSCONTROLFLOW_H
#include "llvm/IR/CFG.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Passes/PassBuilder.h"
#include "llvm/Passes/PassPlugin.h"
#include "llvm/Transforms/Utils/Cloning.h"
#include <random>
#include "CommandLine.h"

namespace obfuscator {

// true, если блок можно безопасно "удвоить"
static bool isEligible(llvm::BasicBlock &BB) {
    if (BB.hasAddressTaken())
        return false;
    if (BB.isEHPad())
        return false;

    llvm::Instruction *Term = BB.getTerminator();
    // Clone only ordinary terminators without an SSA result.
    if (!llvm::isa_and_nonnull<llvm::BranchInst, llvm::SwitchInst, llvm::ReturnInst>(Term))
        return false;
    if (BB.getTerminatingMustTailCall() || BB.getTerminatingDeoptimizeCall())
        return false;
    return true;
}

// Each invocation has its own seed in its stack frame.
static llvm::Value *buildOpaquePredicate(llvm::IRBuilder<> &B, llvm::AllocaInst *Opaque) {
    auto *I32 = B.getInt32Ty();

    llvm::Value *X = B.CreateLoad(I32, Opaque, /*isVolatile=*/true, "x");
    llvm::Value *XPlus1 = B.CreateAdd(X, B.getInt32(1));
    llvm::Value *Prod = B.CreateMul(X, XPlus1);
    llvm::Value *Bit = B.CreateAnd(Prod, B.getInt32(1));

    B.CreateStore(XPlus1, Opaque, /*isVolatile=*/true);

    return B.CreateICmpEQ(Bit, B.getInt32(0), "opaque.cond");
}

static void applyBogusControlFlow(llvm::BasicBlock &BB, std::mt19937 &RNG, llvm::AllocaInst *Seed) {
    llvm::Function &F = *BB.getParent();

    // 1. Выносим терминатор в отдельный блок: BB получает безусловный br на
    //    Tail, а Tail содержит только исходный терминатор.
    llvm::Instruction *Term = BB.getTerminator();
    llvm::BasicBlock *Tail = BB.splitBasicBlock(Term, BB.getName() + ".bcf.tail");

    // 2. Клонируем Tail — это даёт альтернативную (фиктивную) ветвь, которая
    //    на самом деле никогда не исполняется, но выглядит корректной.
    //    Tail состоит только из терминатора, использующего значения,
    //    определённые выше по дереву доминаторов (в BB или раньше), поэтому
    //    remapInstructionsInBlocks достаточно; PHI-узлы здесь не нужны.
    llvm::ValueToValueMapTy VMap;
    llvm::BasicBlock *AltTail = llvm::CloneBasicBlock(Tail, VMap, ".bcf.alt", &F);
    llvm::remapInstructionsInBlocks({AltTail}, VMap);

    // 3. PHI-узлы в преемниках Tail должны получить дополнительный входящий
    //    путь из AltTail с тем же значением, что и из Tail.
    for (llvm::BasicBlock *Succ : successors(Tail)) {
        for (llvm::PHINode &PN : Succ->phis()) {
            llvm::Value *IncomingFromTail = PN.getIncomingValueForBlock(Tail);
            PN.addIncoming(IncomingFromTail, AltTail);
        }
    }

    // 4. Заменяем безусловный переход BB -> Tail на условный переход по
    //    непрозрачному предикату: BB -> Tail | AltTail.
    llvm::Instruction *OldBr = BB.getTerminator();
    llvm::IRBuilder<> B(OldBr);
    llvm::Value *Cond = buildOpaquePredicate(B, Seed);

    // Случайно выбираем, какая ветвь объявляется "истинной", чтобы не давать
    // анализатору постоянный шаблон, за который можно зацепиться.
    bool Swap = (RNG() & 1) != 0;
    llvm::BasicBlock *TrueDst = Swap ? AltTail : Tail;
    llvm::BasicBlock *FalseDst = Swap ? Tail : AltTail;
    llvm::Value *FinalCond = Swap ? B.CreateNot(Cond) : Cond;

    B.CreateCondBr(FinalCond, TrueDst, FalseDst);
    OldBr->eraseFromParent();
}

struct BogusControlFlowPass : llvm::PassInfoMixin<BogusControlFlowPass> {
    llvm::PreservedAnalyses run(llvm::Function &F, llvm::FunctionAnalysisManager &) {
        if (F.isDeclaration() || F.hasFnAttribute(llvm::Attribute::Naked))
            return llvm::PreservedAnalyses::all();

        std::mt19937 RNG(std::hash<std::string>{}(F.getName().str()));
        std::uniform_int_distribution<int> Dist(1, 100);
        const int ProbVal = ObfuscationProbability.getValue();

        // Собираем список блоков заранее — новые блоки, добавленные по ходу
        // дела, сами обрабатываться не должны.
        llvm::SmallVector<llvm::BasicBlock *, 32> Targets;
        for (llvm::BasicBlock &BB : F)
            if (isEligible(BB) && Dist(RNG) <= ProbVal)
                Targets.push_back(&BB);

        if (Targets.empty())
            return llvm::PreservedAnalyses::all();

        llvm::IRBuilder<> Entry(&*F.getEntryBlock().getFirstInsertionPt());
        auto *Seed = Entry.CreateAlloca(Entry.getInt32Ty(), nullptr, "bcf.seed");
        Entry.CreateStore(Entry.getInt32(0x9E3779B9), Seed);
        for (llvm::BasicBlock *BB : Targets)
            applyBogusControlFlow(*BB, RNG, Seed);

#ifndef NDEBUG
        if (llvm::verifyFunction(F, &llvm::errs()))
            llvm::report_fatal_error("BogusControlFlow broke the IR of function " + F.getName());
#endif

        return llvm::PreservedAnalyses::none();
    }

    static bool isRequired() { return true; }
};

} // namespace obfuscator

#endif // OBFUSCATOR_BOGUSCONTROLFLOW_H
