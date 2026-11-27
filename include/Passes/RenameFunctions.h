#ifndef OBFUSCATOR_RENAMEFUNCTIONS_H
#define OBFUSCATOR_RENAMEFUNCTIONS_H

#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/IR/InlineAsm.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Mangler.h"
#include "llvm/IR/Module.h"
#include "llvm/IR/PassManager.h"

namespace obfuscator {

struct RenameFunctionsPass : llvm::PassInfoMixin<RenameFunctionsPass> {
    static llvm::PreservedAnalyses run(llvm::Module &M, llvm::ModuleAnalysisManager &) {
        // Ассемблер может собирать имена символов из макросов. LLVM не
        // обновляет такие ссылки при переименовании Function.
        if (!M.getModuleInlineAsm().empty())
            return llvm::PreservedAnalyses::all();
        for (auto &F : M) {
            for (auto &I : llvm::instructions(F)) {
                auto *Call = llvm::dyn_cast<llvm::CallBase>(&I);
                if (!Call || !Call->isInlineAsm())
                    continue;
                auto *Asm = llvm::cast<llvm::InlineAsm>(Call->getCalledOperand());
                if (!Asm->getAsmString().empty())
                    return llvm::PreservedAnalyses::all();
            }
        }

        llvm::SmallVector<llvm::GlobalValue *, 8> Used;
        llvm::collectUsedGlobalVariables(M, Used, false);
        llvm::collectUsedGlobalVariables(M, Used, true);
        llvm::SmallPtrSet<llvm::GlobalValue *, 8> Retained(Used.begin(), Used.end());

        llvm::Mangler Mangler;
        auto symbolName = [&](const llvm::GlobalValue &GV, bool CannotUsePrivateLabel) {
            llvm::SmallString<64> Symbol;
            Mangler.getNameWithPrefix(Symbol, &GV, CannotUsePrivateLabel);
            return Symbol;
        };
        llvm::StringSet<> Reserved;
        for (const auto &GV : M.global_values()) {
            if (!GV.hasName())
                continue;
            Reserved.insert(symbolName(GV, false));
            if (GV.hasPrivateLinkage())
                Reserved.insert(symbolName(GV, true));
        }

        unsigned NextID = 0;
        bool Changed = false;
        for (auto &F : M) {
            llvm::StringRef Name = F.getName();
            if (F.isDeclaration() || !F.hasLocalLinkage() || F.hasComdat() || Retained.contains(&F) ||
                Name.empty() || Name == "main" || Name.front() == '\1' || Name.starts_with("llvm."))
                continue;

            // Уже обезличенное имя оставляем при повторном запуске.
            llvm::StringRef Suffix = Name;
            if (Suffix.consume_front("_f.") && !Suffix.empty() &&
                Suffix.find_first_not_of("0123456789") == llvm::StringRef::npos)
                continue;

            for (;;) {
                auto Candidate = "_f." + llvm::utostr(NextID++);
                if (M.getNamedValue(Candidate))
                    continue;
                F.setName(Candidate);
                auto Symbol = symbolName(F, false);
                auto LinkerSymbol = symbolName(F, true);
                if (Reserved.contains(Symbol) || Reserved.contains(LinkerSymbol))
                    continue;
                Reserved.insert(Symbol);
                Reserved.insert(LinkerSymbol);
                break;
            }
            Changed = true;
        }
        return Changed ? llvm::PreservedAnalyses::none() : llvm::PreservedAnalyses::all();
    }
};

}
#endif
