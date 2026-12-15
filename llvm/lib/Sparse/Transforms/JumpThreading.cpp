//===- JumpThreading.cpp - Skipping branches known along an edge ----------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The explanation is in include/CompAlgo/Sparse/Transforms/JumpThreading.h;
// the section numbers below refer to it.
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Sparse/Transforms/JumpThreading.h"
#include "CompAlgo/Essentials/Analysis/NaturalLoops.h"
#include "CompAlgo/Sparse/Analysis/ValueRanges.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Support/raw_ostream.h"

using namespace llvm;

namespace compalgo {

namespace {

constexpr unsigned MaxRounds = 8;

struct Thread {
  BasicBlock *P, *B, *T;
  bool Outcome; // The value of B's condition along P -> B.
};

/// Section 3: B only decides, and nothing outside B sees its values but
/// the phis of its successors.
bool onlyDecides(BasicBlock *B, Value *Cond) {
  for (Instruction &I : *B) {
    if (I.isTerminator())
      continue;
    if (!isa<PHINode>(I) && &I != Cond)
      return false;
    for (Use &U : I.uses()) {
      auto *User = cast<Instruction>(U.getUser());
      if (User->getParent() == B)
        continue;
      auto *Phi = dyn_cast<PHINode>(User);
      if (!Phi || Phi->getIncomingBlock(U) != B)
        return false;
    }
  }
  return true;
}

/// \p V as it is along P -> B: a phi of B is its entry for P.
Value *alongEdge(Value *V, BasicBlock *P, BasicBlock *B) {
  if (auto *Phi = dyn_cast<PHINode>(V); Phi && Phi->getParent() == B)
    return Phi->getIncomingValueForBlock(P);
  return V;
}

/// Section 2: the value of \p Cond along P -> B, if known.
std::optional<bool> decideAlong(Value *Cond, BasicBlock *P, BasicBlock *B,
                                const ValueRanges &VR) {
  auto *Cmp = dyn_cast<ICmpInst>(Cond);
  if (Cmp && Cmp->getParent() == B) {
    Value *A = alongEdge(Cmp->getOperand(0), P, B);
    Value *C = alongEdge(Cmp->getOperand(1), P, B);
    if (!A->getType()->isIntegerTy() ||
        A->getType()->getIntegerBitWidth() > 64 ||
        (A->getType()->isIntegerTy(1) && Cmp->isSigned()))
      return std::nullopt;
    Range RA = VR.getOnEdge(A, P, B), RC = VR.getOnEdge(C, P, B);
    if (RA.Empty || RC.Empty)
      return std::nullopt;
    return decideCompare(Cmp->getPredicate(), RA, RC);
  }

  Value *V = alongEdge(Cond, P, B);
  if (auto *CI = dyn_cast<ConstantInt>(V))
    return CI->isOne();
  Range R = VR.getOnEdge(V, P, B);
  if (R.isSingle())
    return R.Lo != 0;
  return std::nullopt;
}

bool canRedirect(BasicBlock *P) {
  return !isa<IndirectBrInst>(P->getTerminator()) &&
         !isa<CallBrInst>(P->getTerminator());
}

/// Redirects every edge P -> B to T.
void apply(const Thread &Th) {
  auto [P, B, T, Outcome] = Th;
  Instruction *Term = P->getTerminator();
  Value *Cond = cast<CondBrInst>(B->getTerminator())->getCondition();
  unsigned Edges = count(successors(P), B);
  // T's phis: what came through B, as it is for P; read before B's phis
  // lose their entries for P.
  SmallVector<std::pair<PHINode *, Value *>, 4> NewEntries;
  for (PHINode &Phi : T->phis()) {
    Value *V = Phi.getIncomingValueForBlock(B);
    NewEntries.push_back(
        {&Phi, V == Cond ? ConstantInt::getBool(B->getContext(), Outcome)
                         : alongEdge(V, P, B)});
  }
  for (unsigned K = 0; K < Edges; ++K)
    B->removePredecessor(P, /*KeepOneInputPHIs=*/true);
  for (unsigned K = 0; K < Term->getNumSuccessors(); ++K)
    if (Term->getSuccessor(K) == B)
      Term->setSuccessor(K, T);
  for (auto &[Phi, V] : NewEntries)
    for (unsigned K = 0; K < Edges; ++K)
      Phi->addIncoming(V, P);
}

/// One round: every thread found with the current ranges.
bool threadAll(Function &F, const ValueRanges &VR, const NaturalLoops &NL) {
  SmallPtrSet<BasicBlock *, 8> Headers;
  for (const NaturalLoop &L : NL.loops())
    Headers.insert(L.Header);

  SmallVector<Thread, 8> Threads;
  for (BasicBlock &B : F) {
    auto *Br = dyn_cast<CondBrInst>(B.getTerminator());
    if (!Br || !VR.isExecutable(&B) || Headers.contains(&B) ||
        Br->getSuccessor(0) == Br->getSuccessor(1) ||
        !onlyDecides(&B, Br->getCondition()))
      continue;
    SmallPtrSet<BasicBlock *, 4> Seen;
    for (BasicBlock *P : predecessors(&B)) {
      if (!Seen.insert(P).second || !VR.isExecutable(P, &B) || !canRedirect(P))
        continue;
      std::optional<bool> D = decideAlong(Br->getCondition(), P, &B, VR);
      if (!D)
        continue;
      BasicBlock *T = Br->getSuccessor(*D ? 0 : 1);
      if (T == &B)
        continue;
      Threads.push_back({P, &B, T, *D});
    }
  }

  bool Changed = false;
  for (const Thread &Th : Threads) {
    // An earlier thread may have changed the picture.
    if (!is_contained(predecessors(Th.B), Th.P))
      continue;
    if (!Th.T->phis().empty() && is_contained(predecessors(Th.T), Th.P))
      continue; // Two entries for P in T's phis (CleanCFG.h, section 3).
    apply(Th);
    Changed = true;
  }
  return Changed;
}

} // namespace

PreservedAnalyses JumpThreadingPass::run(Function &F,
                                         FunctionAnalysisManager &FAM) {
  bool Changed = false;
  for (unsigned K = 0; K < MaxRounds; ++K) {
    if (!threadAll(F, FAM.getResult<ValueRangesAnalysis>(F),
                   FAM.getResult<NaturalLoopsAnalysis>(F)))
      break;
    FAM.invalidate(F, PreservedAnalyses::none());
    Changed = true;
  }
  if (!Changed)
    return PreservedAnalyses::all();
  assert(!verifyFunction(F, &errs()) && "thread-jumps broke the IR");
  return PreservedAnalyses::none();
}

} // namespace compalgo
