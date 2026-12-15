//===- SimpleConstProp.cpp - Simple constant propagation on SSA -----------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Simple constant propagation. The explanation, with a worked example and
// the limitations, is in
// include/CompAlgo/Essentials/Transforms/SimpleConstProp.h; the section
// numbers below refer to it.
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Essentials/Transforms/SimpleConstProp.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Analysis/ConstantFolding.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/InstIterator.h"
#include "llvm/IR/Instructions.h"

using namespace llvm;

namespace compalgo {

/// Section 1: a phi is the constant C if every incoming value is C.
static Constant *foldPhi(const PHINode &Phi) {
  Constant *Common = nullptr;
  for (Value *In : Phi.incoming_values()) {
    auto *C = dyn_cast<Constant>(In);
    if (!C || (Common && C != Common))
      return nullptr; // Not a constant, or a different one.
    Common = C;
  }
  return Common;
}

/// Section 1: the constant value of \p I, or null. Phis by our rule; the
/// rest by LLVM's folder, which returns null unless all operands are
/// constants (and for instructions without a value, such as `br`).
static Constant *fold(const Instruction &I, const DataLayout &DL) {
  if (auto *Phi = dyn_cast<PHINode>(&I))
    return foldPhi(*Phi);
  return ConstantFoldInstruction(&I, DL);
}

/// The worklist of section 3: a vector, plus a set of what is in it, so
/// that nothing is in it twice.
class Worklist {
public:
  void push(Instruction *I) {
    if (InList.insert(I).second)
      List.push_back(I);
  }
  Instruction *pop() {
    Instruction *I = List.pop_back_val();
    InList.erase(I);
    return I;
  }
  bool empty() const { return List.empty(); }

private:
  SmallVector<Instruction *, 32> List;
  SmallPtrSet<Instruction *, 32> InList;
};

PreservedAnalyses SimpleConstPropPass::run(Function &F,
                                           FunctionAnalysisManager &) {
  const DataLayout &DL = F.getDataLayout();

  // Push in reverse, so that pop() returns the instructions in program
  // order, as in the worked example. (Any order gives the same result.)
  Worklist WL;
  SmallVector<Instruction *, 32> All;
  for (Instruction &I : instructions(F))
    All.push_back(&I);
  for (Instruction *I : reverse(All))
    WL.push(I);

  bool Changed = false;
  while (!WL.empty()) {
    Instruction *I = WL.pop();
    Constant *C = fold(*I, DL);
    if (!C)
      continue;

    // Each user is about to get a constant operand: look at it again.
    for (User *U : I->users())
      WL.push(cast<Instruction>(U));
    I->replaceAllUsesWith(C);
    Changed = true;

    // I now has no uses. Delete it, unless it does something besides
    // computing its value. It is not in the worklist (pop() took it out,
    // and push() never adds a second copy), so nothing refers to it.
    if (!I->mayHaveSideEffects())
      I->eraseFromParent();
  }

  if (!Changed)
    return PreservedAnalyses::all();
  // Branches keep their targets (`br i1 true` still has two): the CFG is
  // unchanged.
  PreservedAnalyses PA;
  PA.preserveSet<CFGAnalyses>();
  return PA;
}

} // namespace compalgo
