//===- ADCE.cpp - Aggressive dead code elimination ------------------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Mark-and-sweep ADCE. The explanation, with a worked example, is in
// include/CompAlgo/Sparse/Transforms/ADCE.h; the section numbers below
// refer to it.
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes=aggressive-dce -S test.ll
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Sparse/Transforms/ADCE.h"
#include "CompAlgo/Essentials/Analysis/PostDominators.h"
#include "CompAlgo/Foundations/Analysis/EdgeClassification.h"
#include "CompAlgo/Sparse/Analysis/ControlDependence.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/Transforms/Utils/Local.h"

#ifndef NDEBUG
#include "CompAlgo/Foundations/Analysis/DFSOrder.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Support/raw_ostream.h"
#endif

using namespace llvm;

namespace compalgo {

namespace {

/// The mark phase (section 3): the set of live instructions.
class Marker {
public:
  Marker(Function &F, const PostDomTree &PDT, const ControlDependence &CD,
         const EdgeClassification<Function *> &Edges)
      : CD(CD) {
    markRoots(F, PDT, Edges);
    propagate();
  }

  bool isLive(const Instruction *I) const { return Live.contains(I); }

private:
  /// Is \p I useful on its own?
  static bool isRoot(const Instruction &I) {
    if (I.mayHaveSideEffects())
      return true; // Stores, most calls, volatile accesses.
    // Only br and switch can be rewritten (section 3, sweep); every other
    // terminator (ret, unreachable, ...) stays. (This LLVM has two classes
    // for br: UncondBrInst and CondBrInst.)
    return I.isTerminator() && !isa<UncondBrInst>(I) && !isa<CondBrInst>(I) &&
           !isa<SwitchInst>(I);
  }

  void markRoots(Function &F, const PostDomTree &PDT,
                 const EdgeClassification<Function *> &Edges) {
    for (BasicBlock &BB : F) {
      for (Instruction &I : BB)
        if (isRoot(I))
          mark(&I);

      // Section 5: a branch in, or into, code that never exits.
      bool IntoNoExit = !PDT.reachesExit(&BB);
      for (BasicBlock *Succ : successors(&BB))
        IntoNoExit |= !PDT.reachesExit(Succ);
      if (IntoNoExit)
        mark(BB.getTerminator());
    }

    // Section 5: without mustprogress, keep every loop: the branch at the
    // source of each back edge is a root.
    if (!F.mustProgress())
      for (const auto &E : Edges.edges())
        if (E.Kind == EdgeKind::Back)
          mark(E.From->getTerminator());
  }

  /// Rules a, b and c, until the worklist is empty.
  void propagate() {
    while (!Worklist.empty()) {
      Instruction *I = Worklist.pop_back_val();

      // a. The definitions of its operands. (Arguments and constants need
      //    nothing.)
      for (Value *Op : I->operands())
        if (auto *Def = dyn_cast<Instruction>(Op))
          mark(Def);

      // b. Its block is live, so the branches it depends on are live. Each
      //    block needs this only once.
      BasicBlock *BB = I->getParent();
      if (LiveBlocks.insert(BB).second)
        for (BasicBlock *X : CD.controllers(BB))
          mark(X->getTerminator());

      // c. A phi needs the edges its values arrive on.
      if (auto *Phi = dyn_cast<PHINode>(I))
        for (BasicBlock *Pred : Phi->blocks())
          mark(Pred->getTerminator());
    }
  }

  void mark(Instruction *I) {
    if (Live.insert(I).second)
      Worklist.push_back(I);
  }

  const ControlDependence &CD;
  DenseSet<const Instruction *> Live;
  SmallPtrSet<const BasicBlock *, 16> LiveBlocks;
  SmallVector<Instruction *, 32> Worklist;
};

/// Section 3, sweep: replaces the dead br or switch ending \p BB by a jump to
/// one successor, and removes the phi entries of the other edges.
void rewriteDeadBranch(BasicBlock *BB, const PostDomTree &PDT) {
  Instruction *Term = BB->getTerminator();
  BasicBlock *IPDom = PDT.getIPDom(BB);
  BasicBlock *Target =
      is_contained(successors(BB), IPDom) ? IPDom : Term->getSuccessor(0);

  // One edge to Target stays; every other edge goes, including extra edges
  // to Target itself (a switch with two cases to the same block). Each
  // removePredecessor() call removes one phi entry for BB.
  bool Kept = false;
  for (BasicBlock *Succ : successors(BB)) {
    if (Succ == Target && !Kept) {
      Kept = true;
      continue;
    }
    Succ->removePredecessor(BB, /*KeepOneInputPHIs=*/true);
  }

  UncondBrInst::Create(Target, Term->getIterator());
  Term->eraseFromParent();
}

#ifndef NDEBUG
/// The side effects and returns in blocks reachable from the entry: ADCE
/// must never delete one.
unsigned countUseful(Function &F) {
  DFSOrder<Function *> DFS(&F);
  unsigned N = 0;
  for (BasicBlock *BB : DFS.preorder())
    for (Instruction &I : *BB)
      if (I.mayHaveSideEffects() || isa<ReturnInst>(I))
        ++N;
  return N;
}
#endif

} // namespace

PreservedAnalyses ADCEPass::run(Function &F, FunctionAnalysisManager &FAM) {
  if (F.isDeclaration())
    return PreservedAnalyses::all();

#ifndef NDEBUG
  unsigned UsefulBefore = countUseful(F);
#endif

  // Mark (section 3). All analyses are read before the IR changes.
  const PostDomTree &PDT = FAM.getResult<PostDominatorsAnalysis>(F);
  Marker M(F, PDT, FAM.getResult<ControlDependenceAnalysis>(F),
           FAM.getResult<EdgeClassificationAnalysis>(F));

  // Sweep. First the dead branches: they may read dead values, which go
  // next.
  bool Changed = false;
  for (BasicBlock &BB : F) {
    Instruction *Term = BB.getTerminator();
    if (!M.isLive(Term) && Term->getNumSuccessors() > 1) {
      rewriteDeadBranch(&BB, PDT);
      Changed = true;
    }
  }

  // Then the dead instructions. A dead value is used only by dead
  // instructions (a live user would have made it live), so drop every
  // dead instruction's operands first; then none of them is still used
  // and all can be erased in any order.
  SmallVector<Instruction *, 32> Dead;
  for (BasicBlock &BB : F)
    for (Instruction &I : BB)
      if (!M.isLive(&I) && !I.isTerminator())
        Dead.push_back(&I);
  for (Instruction *I : Dead)
    I->dropAllReferences();
  for (Instruction *I : Dead)
    I->eraseFromParent();
  Changed |= !Dead.empty();

  // Finally the blocks the rewritten branches no longer reach.
  Changed |= removeUnreachableBlocks(F);

#ifndef NDEBUG
  assert(!verifyFunction(F, &errs()) && "ADCE produced invalid IR");
  assert(countUseful(F) == UsefulBefore && "ADCE deleted a side effect");
#endif

  return Changed ? PreservedAnalyses::none() : PreservedAnalyses::all();
}

} // namespace compalgo
