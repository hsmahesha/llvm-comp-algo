//===- CleanCFG.cpp - Removing useless control flow -----------------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The explanation is in include/CompAlgo/Essentials/Transforms/CleanCFG.h;
// the section numbers below refer to it.
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Essentials/Transforms/CleanCFG.h"
#include "llvm/ADT/DepthFirstIterator.h"
#include "llvm/ADT/PostOrderIterator.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/ValueHandle.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Support/raw_ostream.h"

using namespace llvm;

namespace compalgo {

namespace {

/// Replaces \p BB's conditional branch by `br Keep`; the other successor
/// loses the predecessor.
void toUnconditional(BasicBlock *BB, BasicBlock *Keep) {
  auto *Br = cast<CondBrInst>(BB->getTerminator());
  BasicBlock *Drop =
      Br->getSuccessor(0) == Keep ? Br->getSuccessor(1) : Br->getSuccessor(0);
  // One phi entry per edge: drop one even when Drop == Keep (rule 1).
  Drop->removePredecessor(BB, /*KeepOneInputPHIs=*/true);
  UncondBrInst::Create(Keep, Br->getIterator());
  Br->eraseFromParent();
}

/// Rules 0 and 1.
bool foldBranch(BasicBlock *BB) {
  auto *Br = dyn_cast<CondBrInst>(BB->getTerminator());
  if (!Br)
    return false;
  if (Br->getSuccessor(0) == Br->getSuccessor(1)) {
    toUnconditional(BB, Br->getSuccessor(0));
    return true;
  }
  if (auto *C = dyn_cast<ConstantInt>(Br->getCondition())) {
    toUnconditional(BB, Br->getSuccessor(C->isOne() ? 0 : 1));
    return true;
  }
  return false;
}

/// Section 3: can \p S get edges from \p NewPreds carrying the phi values
/// \p S now gets from \p From? Not if a new predecessor already reaches
/// S with a different value.
bool noPhiConflict(BasicBlock *S, ArrayRef<BasicBlock *> NewPreds,
                   BasicBlock *From) {
  for (BasicBlock *P : NewPreds) {
    if (!is_contained(predecessors(S), P))
      continue;
    for (PHINode &Phi : S->phis())
      if (Phi.getIncomingValueForBlock(P) != Phi.getIncomingValueForBlock(From))
        return false;
  }
  return true;
}

bool canRedirect(BasicBlock *P) {
  return !isa<IndirectBrInst>(P->getTerminator()) &&
         !isa<CallBrInst>(P->getTerminator());
}

/// Rule 2: \p B holds only `br S`.
bool removeEmpty(BasicBlock *B) {
  auto *Br = dyn_cast<UncondBrInst>(B->getTerminator());
  if (!Br || &B->front() != Br || B->isEntryBlock())
    return false;
  BasicBlock *S = Br->getSuccessor(0);
  if (S == B)
    return false; // An empty infinite loop.
  SmallVector<BasicBlock *, 4> Preds;
  for (BasicBlock *P : predecessors(B))
    if (!is_contained(Preds, P))
      Preds.push_back(P);
  if (Preds.empty() || !all_of(Preds, canRedirect) ||
      !noPhiConflict(S, Preds, B))
    return false;
  // S's phis: B's entry, once per edge from each predecessor.
  for (PHINode &Phi : S->phis()) {
    Value *V = Phi.getIncomingValueForBlock(B);
    Phi.removeIncomingValue(B, /*DeletePHIIfEmpty=*/false);
    for (BasicBlock *P : predecessors(B))
      Phi.addIncoming(V, P);
  }
  for (BasicBlock *P : Preds) {
    Instruction *T = P->getTerminator();
    for (unsigned K = 0; K < T->getNumSuccessors(); ++K)
      if (T->getSuccessor(K) == B)
        T->setSuccessor(K, S);
  }
  B->eraseFromParent();
  return true;
}

/// Rule 3: \p B ends in `br C`, and only B jumps to C.
bool combine(BasicBlock *B) {
  auto *Br = dyn_cast<UncondBrInst>(B->getTerminator());
  if (!Br)
    return false;
  BasicBlock *C = Br->getSuccessor(0);
  if (C == B || C->getSinglePredecessor() != B)
    return false;
  for (PHINode &Phi : make_early_inc_range(C->phis())) {
    Phi.replaceAllUsesWith(Phi.getIncomingValue(0));
    Phi.eraseFromParent();
  }
  // C's successors now see B as their predecessor.
  C->replaceSuccessorsPhiUsesWith(B);
  Br->eraseFromParent();
  B->splice(B->end(), C);
  C->eraseFromParent();
  return true;
}

/// Rule 4: \p B ends in `br C`, and C holds only a conditional branch.
bool hoistBranch(BasicBlock *B) {
  auto *Br = dyn_cast<UncondBrInst>(B->getTerminator());
  if (!Br)
    return false;
  BasicBlock *C = Br->getSuccessor(0);
  auto *CBr = dyn_cast<CondBrInst>(C->getTerminator());
  if (C == B || !CBr || &C->front() != CBr)
    return false;
  BasicBlock *X = CBr->getSuccessor(0), *Y = CBr->getSuccessor(1);
  if (X == C || Y == C || !noPhiConflict(X, {B}, C) ||
      !noPhiConflict(Y, {B}, C))
    return false;
  // X and Y get B as a predecessor, with C's values.
  for (BasicBlock *S : {X, Y}) {
    for (PHINode &Phi : S->phis())
      Phi.addIncoming(Phi.getIncomingValueForBlock(C), B);
    if (X == Y)
      break;
  }
  C->removePredecessor(B, /*KeepOneInputPHIs=*/true);
  Instruction *New = CBr->clone();
  New->insertBefore(Br->getIterator());
  Br->eraseFromParent();
  return true;
}

/// Blocks no path from the entry reaches.
bool removeUnreachable(Function &F) {
  SmallPtrSet<BasicBlock *, 32> Reached;
  for (BasicBlock *BB : depth_first(&F.getEntryBlock()))
    Reached.insert(BB);
  SmallVector<BasicBlock *, 8> Dead;
  for (BasicBlock &BB : F)
    if (!Reached.contains(&BB))
      Dead.push_back(&BB);
  for (BasicBlock *BB : Dead) {
    for (BasicBlock *S : successors(BB))
      if (Reached.contains(S))
        S->removePredecessor(BB, /*KeepOneInputPHIs=*/true);
    BB->dropAllReferences();
  }
  for (BasicBlock *BB : Dead) {
    // Dead code can only be used by dead code.
    for (Instruction &I : *BB)
      I.replaceAllUsesWith(PoisonValue::get(I.getType()));
    BB->eraseFromParent();
  }
  return !Dead.empty();
}

/// One sweep in postorder; true if anything changed.
bool sweep(Function &F) {
  bool Changed = removeUnreachable(F);
  // The postorder is computed first; a block erased meanwhile is skipped.
  SmallVector<WeakVH, 32> Order;
  for (BasicBlock *BB : post_order(&F.getEntryBlock()))
    Order.push_back(BB);
  for (WeakVH &H : Order) {
    auto *BB = cast_or_null<BasicBlock>(H);
    if (!BB)
      continue;
    if (foldBranch(BB) || removeEmpty(BB) || combine(BB) || hoistBranch(BB))
      Changed = true;
  }
  return Changed;
}

} // namespace

bool cleanCFG(Function &F) {
  bool Changed = false;
  while (sweep(F))
    Changed = true;
  return Changed;
}

PreservedAnalyses CleanCFGPass::run(Function &F, FunctionAnalysisManager &) {
  if (F.isDeclaration() || !cleanCFG(F))
    return PreservedAnalyses::all();
  assert(!verifyFunction(F, &errs()) && "clean-cfg broke the IR");
  return PreservedAnalyses::none();
}

} // namespace compalgo
