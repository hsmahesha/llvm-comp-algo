//===- LoopSimplify.h - Canonical loop form ---------------------*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Put every natural loop (NaturalLoops.h) in the shape loop passes assume,
// by adding empty blocks on edges:
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes=canonicalize-loops -S test.ll
//
// 1. THE CANONICAL FORM
// ---------------------
//   * a preheader: the header's only predecessor outside the loop, which
//     branches only to the header. Code hoisted out of the loop (LICM)
//     goes there, and runs once, only if the loop is entered.
//   * a single latch: one back edge. The loop's "next iteration" values
//     then come in through one phi entry.
//   * dedicated exits: every exit block is entered only from the loop.
//     Code sunk out of the loop, or a value live out of it, then has a
//     place that runs only after the loop.
//
// LLVM's LoopSimplify gives this form, and most of its loop passes
// (LICM, rotation, unrolling, vectorization) require it. Without it each
// would have to fix up the odd shapes itself, as LICM here does for
// preheaders (it calls LLVM's SplitBlockPredecessors, section 2).
//
// 2. ONE TOOL: A BLOCK ON SOME EDGES
// ----------------------------------
// All three cases are the same operation: given a block B and some of its
// predecessors P1..Pk, add a block N with
//
//   P1..Pk -> N -> B,  the other predecessors still -> B
//
// Each phi of B is split: its entries for P1..Pk move to a new phi in N
// (or, with one predecessor, just the value), and B's phi gets one entry
// from N instead. That is:
//
//   preheader:        B = the header, P = the predecessors outside the loop
//   single latch:     B = the header, P = the latches
//   dedicated exit:   B = an exit,    P = its predecessors inside the loop
//
// With k = 1 it is plain critical edge splitting (layer 0). LLVM's helper
// for it is SplitBlockPredecessors.
//
// 3. ORDER
// --------
// Each insertion changes the CFG, so the loops are found again after each
// one, and the first loop still needing a block gets it. Every insertion
// fixes one problem and creates none, so this ends. (LLVM updates its loop
// and dominator trees in place instead of recomputing them.)
//
// 4. LIMITATIONS
// --------------
//   * An edge from an indirectbr or callbr cannot be redirected to a new
//     block (its targets are addresses): such loops are left as they are.
//   * Several latches are merged, not turned into nested loops (LLVM's
//     LoopSimplify may separate a nested loop out of them).
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_LOOPS_TRANSFORMS_LOOPSIMPLIFY_H
#define COMPALGO_LOOPS_TRANSFORMS_LOOPSIMPLIFY_H

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/Twine.h"
#include "llvm/IR/PassManager.h"

namespace llvm {
class BasicBlock;
} // namespace llvm

namespace compalgo {

/// Section 2: a new block between \p Preds and \p BB, phis split. Returns
/// null if an edge cannot be redirected.
llvm::BasicBlock *insertBlockBefore(llvm::BasicBlock *BB,
                                    llvm::ArrayRef<llvm::BasicBlock *> Preds,
                                    const llvm::Twine &Name);

class LoopSimplifyPass : public llvm::OptionalPassInfoMixin<LoopSimplifyPass> {
public:
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_LOOPS_TRANSFORMS_LOOPSIMPLIFY_H
