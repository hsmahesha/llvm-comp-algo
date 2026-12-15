//===- JumpThreading.h - Skipping branches known along an edge --*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// When a branch's outcome is known along one of the edges into its block,
// send that edge straight to the outcome:
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes=thread-jumps,clean-cfg \
//         -S test.ll
//
// 1. THE IDEA
// -----------
//
//   P1: br B            P2: br B              P1: br T     P2: br B
//   B:  %c = phi [true, P1], [%x, P2]   =>    B:  br %x, T, F
//       br %c, T, F
//
// Along P1 -> B, %c is true: P1 can jump to T directly. The branch is not
// decided in general (SCCP cannot fold it), only along one path. Threading
// the jump splits the paths so that each knows more. Short-circuit code
// (`a && b`, `a || b`) and repeated tests (`if (x < 5) ... if (x < 10)`)
// are full of such branches.
//
// 2. KNOWN ALONG AN EDGE
// ----------------------
// The condition of B's branch is decided along P -> B when it is
//   * a phi of B whose entry for P is a constant;
//   * a compare in B whose operands (phis of B taken at their entry for
//     P) have value ranges along P -> B that decide it (ValueRanges.h:
//     the ranges include the conditions of the branches above P);
//   * any other condition whose range along P -> B is decided, e.g. one
//     already branched on above P (`if (c) ... if (c)`).
// The value ranges are what make this a sparse layer-3 pass: LLVM's
// JumpThreading asks LazyValueInfo the same question.
//
// 3. WHICH BLOCKS
// ---------------
// Threading P past B means P no longer runs B's code, so here B must do
// nothing but decide: phis, at most the compare, the branch, and none of
// them used outside B except by the phis of B's successors (which get
// their value for P directly). LLVM's JumpThreading also threads past
// blocks with real code, by *duplicating* B for P and repairing SSA with
// SSAUpdater; it limits the size duplicated.
//
// Also skipped: a loop header B, since redirecting edges into a loop past
// its header can make the loop irreducible (two entries); a T whose phis
// would need two entries for P (CleanCFG.h, section 3).
//
// 4. AFTERWARDS
// -------------
// B loses predecessors, may end up with one or none, and its phis with
// one entry: clean-cfg (layer 1) tidies up. Threading again after that can
// find more, so the pass repeats a few times.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_SPARSE_TRANSFORMS_JUMPTHREADING_H
#define COMPALGO_SPARSE_TRANSFORMS_JUMPTHREADING_H

#include "llvm/IR/PassManager.h"

namespace compalgo {

class JumpThreadingPass
    : public llvm::OptionalPassInfoMixin<JumpThreadingPass> {
public:
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_SPARSE_TRANSFORMS_JUMPTHREADING_H
