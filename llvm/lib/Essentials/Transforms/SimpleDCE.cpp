//===- SimpleDCE.cpp - Simple dead code elimination on SSA ----------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Simple dead code elimination. The explanation, with a worked example and
// the limitations, is in include/CompAlgo/Essentials/Transforms/SimpleDCE.h;
// the section numbers below refer to it.
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Essentials/Transforms/SimpleDCE.h"

#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/Instruction.h"

using namespace llvm;

namespace compalgo {

/// Section 1: deletable without changing what the program does.
static bool isDead(const Instruction &I) {
  // mayHaveSideEffects() covers writing memory (stores, most calls, volatile
  // loads), throwing, and possibly never returning. EH pads (landingpad,
  // ...) must stay where the unwinding code expects them.
  return I.use_empty() && !I.isTerminator() && !I.mayHaveSideEffects() &&
         !I.isEHPad();
}

PreservedAnalyses SimpleDCEPass::run(Function &F, FunctionAnalysisManager &) {
  // Section 3. Seed the worklist with every instruction that is dead now.
  SmallVector<Instruction *, 16> Worklist;
  for (Instruction &I : instructions(F))
    if (isDead(I))
      Worklist.push_back(&I);

  bool Changed = false;
  while (!Worklist.empty()) {
    Instruction *I = Worklist.pop_back_val();

    // Remember the operands before deleting I; once it is gone they cannot
    // be read. A set, so that `mul %x, %x` remembers %x once and %x is not
    // pushed (and later deleted) twice.
    SmallSetVector<Instruction *, 4> Operands;
    for (Value *Op : I->operands())
      if (auto *OpI = dyn_cast<Instruction>(Op))
        Operands.insert(OpI);

    // Removes I from its block and its uses from the operands' use lists.
    I->eraseFromParent();
    Changed = true;

    // An operand whose last use was I is dead now. It had a use until a
    // moment ago, so it is not in the worklist yet.
    for (Instruction *OpI : Operands)
      if (isDead(*OpI))
        Worklist.push_back(OpI);
  }

  if (!Changed)
    return PreservedAnalyses::all();
  // Only instructions that are not terminators were deleted: the CFG, and
  // every analysis that depends only on it (dominators, loops, ...), is
  // unchanged.
  PreservedAnalyses PA;
  PA.preserveSet<CFGAnalyses>();
  return PA;
}

} // namespace compalgo
