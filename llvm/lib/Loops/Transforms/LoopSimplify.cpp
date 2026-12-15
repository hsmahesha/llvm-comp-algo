//===- LoopSimplify.cpp - Canonical loop form -----------------------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The explanation is in include/CompAlgo/Loops/Transforms/LoopSimplify.h;
// the section numbers below refer to it.
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Loops/Transforms/LoopSimplify.h"
#include "CompAlgo/Essentials/Analysis/NaturalLoops.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Support/raw_ostream.h"

using namespace llvm;

namespace compalgo {

BasicBlock *insertBlockBefore(BasicBlock *BB, ArrayRef<BasicBlock *> Preds,
                              const Twine &Name) {
  SmallPtrSet<BasicBlock *, 4> PredSet(Preds.begin(), Preds.end());
  for (BasicBlock *P : PredSet)
    if (isa<IndirectBrInst>(P->getTerminator()) ||
        isa<CallBrInst>(P->getTerminator()))
      return nullptr;

  Function *F = BB->getParent();
  BasicBlock *N = BasicBlock::Create(BB->getContext(), Name, F, BB);
  IRBuilder<> B(N);
  B.CreateBr(BB);

  // Split each phi: the entries of Preds move to N.
  for (PHINode &Phi : BB->phis()) {
    PHINode *NewPhi = nullptr;
    Value *Single = nullptr;
    if (PredSet.size() > 1) {
      NewPhi = PHINode::Create(Phi.getType(), PredSet.size(),
                               Phi.getName() + ".split");
      NewPhi->insertBefore(N->getTerminator()->getIterator());
    }
    for (unsigned K = Phi.getNumIncomingValues(); K-- > 0;) {
      BasicBlock *In = Phi.getIncomingBlock(K);
      if (!PredSet.contains(In))
        continue;
      Value *V = Phi.getIncomingValue(K);
      // A switch may reach BB twice from one block: one entry each, same
      // value; N gets it once.
      if (NewPhi && NewPhi->getBasicBlockIndex(In) < 0)
        NewPhi->addIncoming(V, In);
      Single = V;
      Phi.removeIncomingValue(K, /*DeletePHIIfEmpty=*/false);
    }
    Phi.addIncoming(NewPhi ? NewPhi : Single, N);
  }

  // Redirect the edges.
  for (BasicBlock *P : PredSet) {
    Instruction *T = P->getTerminator();
    for (unsigned S = 0; S < T->getNumSuccessors(); ++S)
      if (T->getSuccessor(S) == BB)
        T->setSuccessor(S, N);
  }
  return N;
}

namespace {

/// Section 3: one block for the first loop that needs it; false if none.
bool simplifyOne(const NaturalLoops &NL) {
  for (const NaturalLoop &L : NL.loops()) {
    BasicBlock *H = L.Header;
    std::string Name = H->getName().str();

    // A preheader.
    if (!L.Preheader) {
      SmallVector<BasicBlock *, 4> Outside;
      for (BasicBlock *P : predecessors(H))
        if (!L.contains(P) && !is_contained(Outside, P))
          Outside.push_back(P);
      if (insertBlockBefore(H, Outside, Name + ".preheader"))
        return true;
    }
    // A single latch.
    if (L.Latches.size() > 1)
      if (BasicBlock *N = insertBlockBefore(H, L.Latches, Name + ".latch")) {
        N->moveAfter(L.Latches.back()); // Where a latch is expected.
        return true;
      }
    // Dedicated exits.
    for (BasicBlock *E : L.Exits) {
      SmallVector<BasicBlock *, 4> Inside;
      bool Shared = false;
      for (BasicBlock *P : predecessors(E)) {
        if (!L.contains(P))
          Shared = true;
        else if (!is_contained(Inside, P))
          Inside.push_back(P);
      }
      if (Shared && insertBlockBefore(E, Inside, E->getName() + ".loopexit"))
        return true;
    }
  }
  return false;
}

} // namespace

PreservedAnalyses LoopSimplifyPass::run(Function &F,
                                        FunctionAnalysisManager &FAM) {
  bool Changed = false;
  while (simplifyOne(FAM.getResult<NaturalLoopsAnalysis>(F))) {
    FAM.invalidate(F, PreservedAnalyses::none());
    Changed = true;
  }
  if (!Changed)
    return PreservedAnalyses::all();
  assert(!verifyFunction(F, &errs()) && "canonicalize-loops broke the IR");
  return PreservedAnalyses::none();
}

} // namespace compalgo
