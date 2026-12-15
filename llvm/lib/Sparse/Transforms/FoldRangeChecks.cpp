//===- FoldRangeChecks.cpp - Compares decided by value ranges -------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The explanation is in
// include/CompAlgo/Sparse/Transforms/FoldRangeChecks.h.
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Sparse/Transforms/FoldRangeChecks.h"
#include "CompAlgo/Sparse/Analysis/ValueRanges.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"

using namespace llvm;

namespace compalgo {

PreservedAnalyses FoldRangeChecksPass::run(Function &F,
                                           FunctionAnalysisManager &FAM) {
  const ValueRanges &VR = FAM.getResult<ValueRangesAnalysis>(F);
  SmallVector<ICmpInst *, 8> Decided;
  for (BasicBlock &BB : F)
    if (VR.isExecutable(&BB))
      for (Instruction &I : BB)
        if (auto *Cmp = dyn_cast<ICmpInst>(&I);
            Cmp && Cmp->getType()->isIntegerTy(1) && VR.get(Cmp).isSingle())
          Decided.push_back(Cmp);
  // Replace after the walk: the ranges were computed for the old code.
  for (ICmpInst *Cmp : Decided) {
    Cmp->replaceAllUsesWith(
        ConstantInt::getBool(Cmp->getContext(), VR.get(Cmp).Lo != 0));
    Cmp->eraseFromParent();
  }
  return Decided.empty() ? PreservedAnalyses::all() : PreservedAnalyses::none();
}

} // namespace compalgo
