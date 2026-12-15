//===- LoopRotation.h - While loops into guarded do-while loops -*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Move a loop's exit test from the top to the bottom:
//
//   $ opt -load-pass-plugin=CompAlgo.so \
//         -passes=canonicalize-loops,rotate-loops -S test.ll
//
// 1. TOP-TESTED AND BOTTOM-TESTED LOOPS
// -------------------------------------
// A `for` or `while` loop compiles to a test at the top:
//
//   preheader:  br header                 preheader:  if (!test0) goto exit
//   header:     if (!test) goto exit      body:       ...
//   body:       ...                 =>    header:     if (test) goto body
//   latch:      br header                 exit:
//   exit:
//
// Rotated, it is `if (test) do { body } while (test)`: a *guard* (a copy
// of the test, before the loop) and a do-while loop whose test is at the
// bottom. The loop runs the same iterations: the guard does the first
// test, the old header the others.
//
// 2. WHY
// ------
//   * Inside the loop the body runs at least once: code hoisted from it
//     into the preheader (LICM) is no longer *speculated* (run on a path
//     where the loop body would not have run); a load can be hoisted.
//   * One branch per iteration instead of two (the test, and the jump
//     back), and the back edge is the taken branch.
//   * The exit test is on the latch: the trip count is "back-edge taken
//     count + 1", the form SCEV and the vectorizer think in.
// LLVM runs LoopRotate early, before LICM.
//
// 3. HOW
// ------
// Let H be the header, Body its successor in the loop, E its exit, L the
// latch. Then:
//   1. Copy H's instructions into the preheader, each header phi replaced
//      by its value from the preheader: the guard computes the first test.
//      The preheader branches to E or Body, like H.
//   2. Body is the new header (entered from the guard and from H), H the
//      new latch, entered only from L. Its phis have one entry left, the
//      value from L: they become that value.
//   3. A value V defined in H and used elsewhere now has two definitions:
//      the copy in the guard (first iteration), and V in H (the others).
//      Where they meet, a phi joins them: at Body for uses in the loop, at
//      E for uses after it. This is the SSA repair of every code
//      duplication (layer 0's SSA construction, on a small scale).
//
// The old L (only `br H`) and H could now be merged; that is CFG
// simplification's job.
//
// 4. WHEN
// -------
// The loop must have a preheader and a single latch (canonicalize-loops),
// the header must exit (an already rotated loop does not), with E the only
// exit of the loop and entered only from H, Body entered only from H,
// and H small (at most 8 instructions to copy; LLVM's limit is similar).
// Copying is not speculation: the guard runs H's code exactly when H
// would have run first; only calls that must not be duplicated
// (noduplicate) stop it.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_LOOPS_TRANSFORMS_LOOPROTATION_H
#define COMPALGO_LOOPS_TRANSFORMS_LOOPROTATION_H

#include "llvm/IR/PassManager.h"

namespace compalgo {

class LoopRotationPass : public llvm::OptionalPassInfoMixin<LoopRotationPass> {
public:
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_LOOPS_TRANSFORMS_LOOPROTATION_H
