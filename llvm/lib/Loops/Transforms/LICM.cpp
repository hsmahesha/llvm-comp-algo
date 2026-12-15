//===- LICM.cpp - Loop-invariant code motion ------------------------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Loop-invariant code motion. The explanation is in
// include/CompAlgo/Loops/Transforms/LICM.h; the section numbers below refer
// to it.
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes=loop-invariant-code-motion \
//         -S test.ll
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Loops/Transforms/LICM.h"
#include "CompAlgo/Essentials/Analysis/NaturalLoops.h"
#include "CompAlgo/Foundations/Analysis/DomTree.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/Analysis/ValueTracking.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/Transforms/Utils/BasicBlockUtils.h"

#ifndef NDEBUG
#include "llvm/IR/Verifier.h"
#include "llvm/Support/raw_ostream.h"
#endif

using namespace llvm;

namespace compalgo {

namespace {

/// Section 5: gives every loop a preheader. Returns true if the CFG
/// changed.
bool insertPreheaders(const NaturalLoops &NL) {
  bool Changed = false;
  for (const NaturalLoop &L : NL.loops()) {
    if (L.Preheader)
      continue;
    SmallVector<BasicBlock *, 4> Outside;
    for (BasicBlock *Pred : predecessors(L.Header))
      if (!L.contains(Pred) && !is_contained(Outside, Pred))
        Outside.push_back(Pred);
    // A preheader exists unless two or more edges enter from outside (or
    // the one entering block has other successors). The entry block is
    // never a loop header, so Outside is never empty.
    SplitBlockPredecessors(L.Header, Outside, ".preheader",
                           /*DT=*/static_cast<DominatorTree *>(nullptr));
    Changed = true;
  }
  return Changed;
}

/// What the loop as a whole allows (sections 2b and 4).
struct LoopFacts {
  bool WritesMemory = false;  // Some instruction may write memory.
  bool MayStopMidway = false; // Some instruction may not return.
};

LoopFacts factsOf(const NaturalLoop &L) {
  LoopFacts Facts;
  for (BasicBlock *BB : L.Blocks)
    for (Instruction &I : *BB) {
      Facts.WritesMemory |= I.mayWriteToMemory();
      Facts.MayStopMidway |= !isGuaranteedToTransferExecutionToSuccessor(&I);
    }
  return Facts;
}

/// Section 2b: \p BB runs on every path from the preheader out of \p L.
bool guaranteedToExecute(const BasicBlock *BB, const NaturalLoop &L,
                         const LoopFacts &Facts,
                         const DomTree<BasicBlock *> &DT) {
  if (L.Exits.empty() || Facts.MayStopMidway)
    return false;
  return all_of(L.Exits, [&](BasicBlock *Exit) {
    return DT.dominates(const_cast<BasicBlock *>(BB), Exit);
  });
}

/// Sections 1, 2 and 4: true if \p I can move to \p L's preheader now.
bool canHoist(Instruction &I, const NaturalLoop &L, const LoopFacts &Facts,
              const DomTree<BasicBlock *> &DT) {
  // Section 1: a pure computation, or a simple load (section 4).
  auto *LI = dyn_cast<LoadInst>(&I);
  if (LI) {
    if (!LI->isSimple() || Facts.WritesMemory)
      return false;
  } else if (!isa<BinaryOperator, CmpInst, CastInst, SelectInst,
                  GetElementPtrInst>(I)) {
    return false;
  }
  // Section 1: every operand is defined outside the loop. An invariant
  // operand visited earlier has already been hoisted, so it is outside too.
  for (Value *Op : I.operands())
    if (auto *OpI = dyn_cast<Instruction>(Op);
        OpI && L.contains(OpI->getParent()))
      return false;
  // Section 2: rule a or rule b.
  return isSafeToSpeculativelyExecute(&I) ||
         guaranteedToExecute(I.getParent(), L, Facts, DT);
}

/// Hoists what it can out of \p L, in one sweep in reverse postorder.
bool hoistLoop(const NaturalLoop &L, const DomTree<BasicBlock *> &DT) {
  LoopFacts Facts = factsOf(L);
  Instruction *Where = L.Preheader->getTerminator();
  bool Changed = false;
  for (BasicBlock *BB : L.Blocks)
    for (Instruction &I : make_early_inc_range(*BB))
      if (canHoist(I, L, Facts, DT)) {
        I.moveBefore(Where->getIterator());
        Changed = true;
      }
  return Changed;
}

/// Section 9: true if \p I can move into \p L's exit block now.
bool canSink(Instruction &I, const NaturalLoop &L,
             const DomTree<BasicBlock *> &DT) {
  // a. A pure computation, not a load.
  if (!isa<BinaryOperator, CmpInst, CastInst, SelectInst, GetElementPtrInst>(I))
    return false;
  // b. Used, but only outside the loop, and not by a phi.
  if (I.use_empty())
    return false;
  for (User *U : I.users()) {
    auto *UI = cast<Instruction>(U);
    if (isa<PHINode>(UI) || L.contains(UI->getParent()))
      return false;
  }
  // c. One exit block, which I's block dominates: I ran in the final
  // iteration.
  return L.Exits.size() == 1 && DT.dominates(I.getParent(), L.Exits.front());
}

/// Sinks what it can out of \p L, bottom-up (section 9).
bool sinkLoop(const NaturalLoop &L, const DomTree<BasicBlock *> &DT) {
  bool Changed = false;
  for (BasicBlock *BB : reverse(L.Blocks))
    for (Instruction &I : make_early_inc_range(reverse(*BB)))
      if (canSink(I, L, DT)) {
        // At the top of the exit: before every use there, and before
        // what sank earlier (later in the chain).
        I.moveBefore(L.Exits.front()->getFirstInsertionPt());
        Changed = true;
      }
  return Changed;
}

} // namespace

PreservedAnalyses LICMPass::run(Function &F, FunctionAnalysisManager &FAM) {
  // Section 5. Making preheaders changes the CFG, so the loops and the
  // dominator tree are computed again afterwards.
  bool CFGChanged = insertPreheaders(FAM.getResult<NaturalLoopsAnalysis>(F));
  if (CFGChanged)
    FAM.invalidate(F, PreservedAnalyses::none());
  const NaturalLoops &NL = FAM.getResult<NaturalLoopsAnalysis>(F);
  const DomTree<BasicBlock *> &DT = FAM.getResult<DomTreeAnalysis>(F);

  // Section 6: loops() lists outer loops before inner ones; go backwards.
  // Hoisting moves instructions between blocks but leaves the CFG alone,
  // so the loops and the tree stay valid throughout.
  bool Changed = CFGChanged;
  for (const NaturalLoop &L : reverse(NL.loops())) {
    assert(L.Preheader && "every loop has a preheader by now");
    Changed |= hoistLoop(L, DT);
    Changed |= sinkLoop(L, DT); // Section 9: what hoisting left.
  }

#ifndef NDEBUG
  // Self-check: a fixed point. Nothing left in any loop can still move.
  for (const NaturalLoop &L : NL.loops()) {
    LoopFacts Facts = factsOf(L);
    for (BasicBlock *BB : L.Blocks)
      for (Instruction &I : *BB)
        if (canHoist(I, L, Facts, DT) || canSink(I, L, DT)) {
          errs() << "LICM: " << I << " could still be moved\n";
          llvm_unreachable("LICM missed an instruction it could move");
        }
  }
  assert(!verifyFunction(F, &errs()) && "LICM produced invalid IR");
#endif

  if (!Changed)
    return PreservedAnalyses::all();
  if (CFGChanged)
    return PreservedAnalyses::none();
  PreservedAnalyses PA;
  PA.preserveSet<CFGAnalyses>();
  return PA;
}

} // namespace compalgo
