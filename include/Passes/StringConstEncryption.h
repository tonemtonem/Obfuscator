#ifndef OBFUSCATOR_STRINGCONSTENCRYPTION_H
#define OBFUSCATOR_STRINGCONSTENCRYPTION_H
#include "llvm/IR/Function.h"
#include "llvm/IR/PassManager.h"
#include "llvm/Passes/PassBuilder.h"
#include "Utils/CryptoUtils.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/BasicBlock.h"
#include "llvm/Support/Alignment.h"
#include "llvm/Analysis/TargetLibraryInfo.h"
#include "llvm/Support/Endian.h"
#include <vector>
#include <array>
#include "llvm/IR/IRBuilder.h"

namespace obfuscator {

struct EncryptionInfo {
    std::array<uint32_t, 4> Key;
    size_t PaddedLength;
};

static void emitXteaDecrypt(llvm::IRBuilder<> &Builder, llvm::Value *BufPtr,
                             uint64_t PaddedLength, llvm::GlobalVariable *EncGV,
                             llvm::GlobalVariable *MaskGV,
                             llvm::Instruction *InsertBefore) {
    using namespace llvm;

    // Восстанавливаем Key[k] = Enc[k] ^ Mask[k] один раз, прежде чем трогать
    // какой-либо блок шифротекста.
    Value *Key[4];
    for (unsigned k = 0; k < 4; ++k) {
        Value *EncPtr = Builder.CreateConstGEP2_64(EncGV->getValueType(), EncGV, 0, k, "key.enc.ptr");
        Value *MaskPtr = Builder.CreateConstGEP2_64(MaskGV->getValueType(), MaskGV, 0, k, "key.mask.ptr");
        Value *EncWord = Builder.CreateLoad(Builder.getInt32Ty(), EncPtr, "key.enc");
        Value *MaskWord = Builder.CreateLoad(Builder.getInt32Ty(), MaskPtr, "key.mask");
        Key[k] = Builder.CreateXor(EncWord, MaskWord, "key.word");
    }

    const uint64_t NumBlocks = PaddedLength / 8;
    if (NumBlocks == 0)
        return; // расшифровывать нечего; padToBlockSize всегда дополняет до >=1 блока

    LLVMContext &Ctx = Builder.getContext();
    Function *F = Builder.GetInsertBlock()->getParent();

    BasicBlock *Preheader = Builder.GetInsertBlock();
    BasicBlock *AfterBB = Preheader->splitBasicBlock(InsertBefore, "xtea.dec.end");
    // splitBasicBlock связал Preheader -> AfterBB новым безусловным переходом;
    // мы его заменяем, чтобы Preheader вместо этого входил в цикл расшифровки.
    Preheader->getTerminator()->eraseFromParent();

    BasicBlock *LoopBB = BasicBlock::Create(Ctx, "xtea.dec.loop", F, AfterBB);

    IRBuilder<> PreB(Preheader);
    PreB.CreateBr(LoopBB);

    IRBuilder<> LB(LoopBB);
    PHINode *IV = LB.CreatePHI(LB.getInt64Ty(), 2, "xtea.i");
    IV->addIncoming(LB.getInt64(0), Preheader);

    Value *ByteOff = LB.CreateMul(IV, LB.getInt64(8), "xtea.blk.off");
    Value *Ptr0 = LB.CreateGEP(LB.getInt8Ty(), BufPtr, ByteOff, "xtea.v0.ptr");
    Value *Off4 = LB.CreateAdd(ByteOff, LB.getInt64(4), "xtea.off4");
    Value *Ptr1 = LB.CreateGEP(LB.getInt8Ty(), BufPtr, Off4, "xtea.v1.ptr");


    Value *V0 = LB.CreateAlignedLoad(LB.getInt32Ty(), Ptr0, Align(1), "xtea.v0");
    Value *V1 = LB.CreateAlignedLoad(LB.getInt32Ty(), Ptr1, Align(1), "xtea.v1");

    constexpr uint32_t Delta = 0x9E3779B9u;
    uint32_t Sum = Delta * 32u;
    for (int round = 0; round < 32; ++round) {
        unsigned Idx1 = (Sum >> 11) & 3u;
        Value *Shl0 = LB.CreateShl(V0, LB.getInt32(4));
        Value *Lshr0 = LB.CreateLShr(V0, LB.getInt32(5));
        Value *T1 = LB.CreateAdd(LB.CreateXor(Shl0, Lshr0), V0);
        Value *Mix1 = LB.CreateXor(T1, LB.CreateAdd(Key[Idx1], LB.getInt32(Sum)));
        V1 = LB.CreateSub(V1, Mix1, "xtea.v1");

        Sum -= Delta;

        unsigned Idx0 = Sum & 3u;
        Value *Shl1 = LB.CreateShl(V1, LB.getInt32(4));
        Value *Lshr1 = LB.CreateLShr(V1, LB.getInt32(5));
        Value *T0 = LB.CreateAdd(LB.CreateXor(Shl1, Lshr1), V1);
        Value *Mix0 = LB.CreateXor(T0, LB.CreateAdd(Key[Idx0], LB.getInt32(Sum)));
        V0 = LB.CreateSub(V0, Mix0, "xtea.v0");
    }

    LB.CreateAlignedStore(V0, Ptr0, Align(1));
    LB.CreateAlignedStore(V1, Ptr1, Align(1));

    Value *INext = LB.CreateAdd(IV, LB.getInt64(1), "xtea.i.next");
    IV->addIncoming(INext, LoopBB);
    Value *Cond = LB.CreateICmpULT(INext, LB.getInt64(NumBlocks), "xtea.cond");
    LB.CreateCondBr(Cond, LoopBB, AfterBB);
}

// Only substitute a temporary buffer when the operation observes the bytes
// synchronously and cannot retain or compare the original address.
static bool canUseTemporary(const llvm::Use &U, llvm::FunctionAnalysisManager &FAM) {
    using namespace llvm;
    auto *I = dyn_cast<Instruction>(U.getUser());
    if (!I || I->getFunction()->hasFnAttribute(Attribute::Naked))
        return false;
    if (auto *Load = dyn_cast<LoadInst>(I))
        return Load->isSimple();

    auto *Call = dyn_cast<CallInst>(I);
    if (!Call || Call->isMustTailCall() ||
        !Call->isArgOperand(&U) || Call->getArgOperandNo(&U) != 0 ||
        !Call->getCalledFunction() || !Call->getCalledFunction()->isDeclaration())
        return false;

    auto &TLI = FAM.getResult<TargetLibraryAnalysis>(*I->getFunction());
    LibFunc Kind;
    return TLI.getLibFunc(*Call, Kind) && TLI.has(Kind) &&
           (Kind == LibFunc_puts || Kind == LibFunc_printf || Kind == LibFunc_strlen);
}

struct StringConstEncryption : llvm::PassInfoMixin<StringConstEncryption> {
    static llvm::PreservedAnalyses run(llvm::Module &M, llvm::ModuleAnalysisManager &AM) {
        using namespace llvm;

        DenseMap<GlobalVariable*, EncryptionInfo> EncryptedGlobals;
        std::vector<GlobalVariable*> ToErase;
        bool Changed = false;
        auto &FAM = AM.getResult<FunctionAnalysisManagerModuleProxy>(M).getManager();
        const auto ByteOrder = M.getDataLayout().isLittleEndian()
            ? endianness::little : endianness::big;

        // Проход 1: находим константные строковые глобали, шифруем их байты на
        // стороне хоста и заменяем каждую на неконстантную глобаль, хранящую
        // шифротекст.
        for (auto &GlobVariable : M.globals()) {
            if (!GlobVariable.hasInitializer() || !GlobVariable.isConstant())
                continue;
            auto *ConstDataArray = dyn_cast<ConstantDataArray>(GlobVariable.getInitializer());
            if (!ConstDataArray || !ConstDataArray->isString()) continue;

            // Трогаем только глобали с локальной (internal/private) линковкой.
            if (!GlobVariable.hasLocalLinkage() || GlobVariable.use_empty() ||
                GlobVariable.getAddressSpace() != 0 || GlobVariable.hasSection() ||
                M.getDataLayout().getAllocaAddrSpace() != 0)
                continue;

            if (!llvm::all_of(GlobVariable.uses(),
                              [&](const Use &U) { return canUseTemporary(U, FAM); }))
                continue;

            Changed = true;

            std::array<uint32_t, 4> Key = generateRandomKey();
            StringRef OriginalString = ConstDataArray->getAsString();
            std::vector<uint8_t> PaddedData = padToBlockSize(OriginalString);
            for (size_t i = 0; i < PaddedData.size(); i += 8) {
                auto *Bytes = PaddedData.data() + i;
                uint32_t Block[] = {support::endian::read32(Bytes, ByteOrder),
                                    support::endian::read32(Bytes + 4, ByteOrder)};
                xteaEncrypt(Block, Key.data());
                support::endian::write32(Bytes, Block[0], ByteOrder);
                support::endian::write32(Bytes + 4, Block[1], ByteOrder);
            }

            Constant *NewInit = ConstantDataArray::get(M.getContext(), PaddedData);
            auto *NewGV = new GlobalVariable(M, NewInit->getType(), /*isConstant=*/false,
                GlobVariable.getLinkage(), NewInit, GlobVariable.getName() + ".encrypted");
            NewGV->setAlignment(GlobVariable.getAlign());
            EncryptedGlobals[NewGV] = {Key, PaddedData.size()};
            GlobVariable.replaceAllUsesWith(NewGV);
            ToErase.push_back(&GlobVariable);
        }

        // Проход 2: для каждой зашифрованной глобали один раз публикуем её
        // (разделённый) ключ, затем вставляем заглушку расшифровки в каждом
        // месте использования, ОДИН раз на использование.
        for (auto &[NewGV, Info] : EncryptedGlobals) {
            std::array<uint32_t, 4> Mask = generateRandomKey();
            std::array<uint32_t, 4> EncKey;
            for (int k = 0; k < 4; ++k)
                EncKey[k] = Info.Key[k] ^ Mask[k];

            Constant *EncConst = ConstantDataArray::get(M.getContext(), ArrayRef<uint32_t>(EncKey.data(), 4));
            auto *EncGV = new GlobalVariable(M, EncConst->getType(), true,
                GlobalValue::PrivateLinkage, EncConst, "xtea.key.enc");

            Constant *MaskConst = ConstantDataArray::get(M.getContext(), ArrayRef<uint32_t>(Mask.data(), 4));
            auto *MaskGV = new GlobalVariable(M, MaskConst->getType(), true,
                GlobalValue::PrivateLinkage, MaskConst, "xtea.key.mask");

            SmallVector<User*, 8> Users(NewGV->users());
            for (User *U : Users) {
                auto *UserInst = dyn_cast<Instruction>(U);
                if (!UserInst) continue; // пользователи-ConstantExpr пока не обрабатываются — этот проход их не поддерживает
                IRBuilder<> Builder(UserInst);
                ArrayType *BufTy = ArrayType::get(Builder.getInt8Ty(), Info.PaddedLength);
                IRBuilder<> Entry(&*UserInst->getFunction()->getEntryBlock().getFirstInsertionPt());
                AllocaInst *Buf = Entry.CreateAlloca(BufTy, nullptr, "dec.buf");
                Buf->setAlignment(std::max(Buf->getAlign(), NewGV->getAlign().valueOrOne()));
                if (auto *Load = dyn_cast<LoadInst>(UserInst))
                    Buf->setAlignment(std::max(Buf->getAlign(), Load->getAlign()));
                if (auto *Call = dyn_cast<CallInst>(UserInst)) {
                    Buf->setAlignment(std::max(Buf->getAlign(), Call->getParamAlign(0).valueOrOne()));
                    // A tail call may discard this frame before reading its argument.
                    if (Call->isTailCall())
                        Call->setTailCallKind(CallInst::TCK_None);
                }
                Builder.CreateMemCpy(Buf, Buf->getAlign(), NewGV, NewGV->getAlign(), Info.PaddedLength);
                Value *BufPtr = Buf;

                emitXteaDecrypt(Builder, BufPtr, Info.PaddedLength, EncGV, MaskGV, UserInst);

                UserInst->replaceUsesOfWith(NewGV, BufPtr);
            }
        }

        for (auto *GV : ToErase)
            GV->eraseFromParent();

        return Changed ? PreservedAnalyses::none() : PreservedAnalyses::all();
    }
};

}
#endif // OBFUSCATOR_STRINGCONSTENCRYPTION_H
