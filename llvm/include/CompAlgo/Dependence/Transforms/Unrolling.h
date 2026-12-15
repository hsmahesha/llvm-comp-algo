//===- Unrolling.h - Loop unrolling ------------------------------*- C++
//-*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Loop unrolling: copy a loop's body several times, so that one trip
// around the loop does the work of several iterations. LLVM's version is
// loop-unroll (LoopUnrollPass.cpp, UnrollLoop in LoopUnroll.cpp).
//
// 1. WHY UNROLL
// -------------
//   for (i = 0; i < 100; i++)        for (i = 0; i < 100; i += 4) {
//     A[i] = B[i] + 1;          =>      A[i]     = B[i]     + 1;
//                                       A[i + 1] = B[i + 1] + 1;
//                                       A[i + 2] = B[i + 2] + 1;
//                                       A[i + 3] = B[i + 3] + 1;
//                                     }
//
//   * Less overhead: one increment, test and branch per 4 iterations.
//   * Bigger blocks: the scheduler can overlap the loads of different
//     iterations; later passes see i + 1, i + 2 as constants apart.
//   * It is the intuition behind vectorization (layer 8): the four
//     statements on the right are one vector statement, A[i:i+4] =
//     B[i:i+4] + 1. The SLP vectorizer finds exactly such groups.
// The cost is code size (instruction cache, compile time), which is why
// compilers limit the factor.
//
// Unrolling never reorders iterations, only copies them in order: it is
// always legal, and needs no dependence test. It is in this layer because
// it is a loop transformation of the same family, and as the step before
// vectorization.
//
// 2. UNROLLING WITH ALL EXIT TESTS
// --------------------------------
// The simplest correct way: copy the whole loop body (header with its exit
// test, and body) U times, one after another:
//
//   header1 -> body1 -> header2 -> body2 -> ... -> headerU -> bodyU -> header1
//
// Each copy's header phis are replaced by the values the previous copy
// computed for the next iteration, and the last copy feeds the phis of the
// first. Every header still tests for the exit, so the loop leaves at the
// right iteration whatever the trip count, even an unknown one.
//
// 3. REMOVING EXIT TESTS: A KNOWN TRIP COUNT
// ------------------------------------------
// With the trip count C known (the mini-SCEV's backedge-taken count: the
// body runs C times), copy k of the header runs for iterations
// k - 1, U + k - 1, 2U + k - 1, ... and leaves when that number is C.
//
//   * Partial unrolling: if U divides C, only copy 1 can ever leave. The
//     other tests are always false: they are removed, and the U bodies
//     become one straight block.
//   * Full unrolling: if C is small (at most 8 here), unroll with
//     U = C + 1 copies: copy C + 1 leaves, the others never do. No back
//     edge is left: the loop is gone.
//
// If U does not divide C, the tests stay. LLVM instead runs the unrolled
// loop without tests for C / U trips and handles the last C mod U
// iterations in a *remainder loop* (an epilogue, or a prologue before),
// even when C is only known at run time ("runtime unrolling"). That is
// the same split the vectorizer makes for its scalar epilogue.
//
// 4. LIMITATIONS
// --------------
//   * Innermost loops in the two-block form: a header with the phis and
//     the exit test, and one body block that is the latch.
//   * The factor is fixed at 4; full unrolling up to 8 iterations.
//   * No value of the loop is used after it.
//
// References:
//   * R. Allen, K. Kennedy. Optimizing Compilers for Modern Architectures,
//     chapter 8.5 (unroll and jam, scalar replacement).
//   * J. Dongarra, A. Hinds. Unrolling Loops in Fortran. Software: Practice
//     and Experience, 1979.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_DEPENDENCE_TRANSFORMS_UNROLLING_H
#define COMPALGO_DEPENDENCE_TRANSFORMS_UNROLLING_H

#include "llvm/IR/PassManager.h"

namespace compalgo {

/// Unrolls every innermost loop in the two-block form, fully if its trip
/// count is small: `opt -passes=unroll-loops`.
class LoopUnrollingPass
    : public llvm::OptionalPassInfoMixin<LoopUnrollingPass> {
public:
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_DEPENDENCE_TRANSFORMS_UNROLLING_H
