//===- CriticalEdgeSplitting.cpp - Split critical CFG edges ---------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Critical edge splitting. The explanation, with a worked example, is in
// include/CompAlgo/Foundations/Transforms/CriticalEdgeSplitting.h; the
// section numbers below refer to it.
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Foundations/Transforms/CriticalEdgeSplitting.h"

#include "llvm/ADT/SmallVector.h"
#include "llvm/Analysis/CFG.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Support/raw_ostream.h"

using namespace llvm;

namespace compalgo {

/// Only edges out of `br` and `switch` are split (section 3).
static bool canSplitEdgesOf(const Instruction *Terminator) {
  return isa<UncondBrInst, CondBrInst, SwitchInst>(Terminator);
}

/// Section 1: is the edge in successor slot \p SuccIndex of \p Terminator
/// critical? predecessors() lists a block once per incoming *edge*, so
/// pred_size counts edges, as it must.
static bool isCritical(const Instruction *Terminator, unsigned SuccIndex) {
  if (Terminator->getNumSuccessors() < 2)
    return false;
  const BasicBlock *To = Terminator->getSuccessor(SuccIndex);
  return pred_size(To) >= 2;
}

/// Section 3, step 2: splits the edge in successor slot \p SuccIndex of
/// \p Terminator by putting a new block on it.
static void splitEdge(Instruction *Terminator, unsigned SuccIndex) {
  BasicBlock *From = Terminator->getParent();
  BasicBlock *To = Terminator->getSuccessor(SuccIndex);

  // a. The new block, placed right after From (as LLVM does), with only a
  //    jump to To.
  BasicBlock *Mid = BasicBlock::Create(
      From->getContext(), From->getName() + "." + To->getName() + "_crit_edge",
      From->getParent(), From->getNextNode());
  UncondBrInst::Create(To, Mid);

  // b. Redirect the edge: From now jumps to Mid instead of To.
  Terminator->setSuccessor(SuccIndex, Mid);

  // c. The phis in To receive this edge's value from Mid now. If From has
  //    several edges to To, each phi has one entry per edge, all with the
  //    same value; getBasicBlockIndex finds the first one still naming
  //    From, so each split takes over exactly one entry.
  for (PHINode &Phi : To->phis())
    Phi.setIncomingBlock(Phi.getBasicBlockIndex(From), Mid);
}

PreservedAnalyses CriticalEdgeSplittingPass::run(Function &F,
                                                 FunctionAnalysisManager &) {
  // Step 1: collect the critical edges before changing anything. This is
  // safe because splitting one edge never changes whether another is
  // critical (section 3), and it keeps us from visiting the new blocks.
  struct Edge {
    Instruction *Terminator;
    unsigned SuccIndex;
  };
  SmallVector<Edge, 8> CriticalEdges;
  for (BasicBlock &BB : F) {
    Instruction *Terminator = BB.getTerminator();
    if (!canSplitEdgesOf(Terminator))
      continue;
    for (unsigned I = 0, E = Terminator->getNumSuccessors(); I != E; ++I) {
      // Self-check: LLVM's own test must agree with ours. Identical edges
      // (several edges P -> S) count as critical, as in our definition.
      assert(isCritical(Terminator, I) ==
                 isCriticalEdge(Terminator, I, /*AllowIdenticalEdges=*/false) &&
             "isCritical disagrees with llvm::isCriticalEdge");
      if (isCritical(Terminator, I))
        CriticalEdges.push_back({Terminator, I});
    }
  }
  if (CriticalEdges.empty())
    return PreservedAnalyses::all();

  // Step 2: split them.
  for (const Edge &E : CriticalEdges)
    splitEdge(E.Terminator, E.SuccIndex);

#ifndef NDEBUG
  // Self-check: the IR is still valid (the phis were updated correctly),
  // and no splittable critical edge is left.
  assert(!verifyFunction(F, &errs()) && "edge splitting broke the IR");
  for (BasicBlock &BB : F) {
    Instruction *Terminator = BB.getTerminator();
    if (canSplitEdgesOf(Terminator))
      for (unsigned I = 0, E = Terminator->getNumSuccessors(); I != E; ++I)
        assert(!isCritical(Terminator, I) && "a critical edge is left");
  }
#endif

  // New blocks and edges: every CFG analysis (dominators, frontiers, ...)
  // must be recomputed. Section 5 explains how they could be updated
  // instead.
  return PreservedAnalyses::none();
}

} // namespace compalgo
