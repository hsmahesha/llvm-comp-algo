//===- Wavefront.h - Parallel inner loops by skewing ------------*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The wavefront transformation: a unimodular transformation
// (UnimodularTransform.h) chosen to make every loop but the outermost
// parallel. It is why compilers skew loops at all.
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes=wavefront -S test.ll
//
// 1. THE PROBLEM
// --------------
// The stencil A[i][j] = A[i - 1][j] + A[i][j - 1] has dependence vectors
// (1, 0) and (0, 1). The i loop carries the first, the j loop the second:
// neither loop can run its iterations in parallel, and interchange does not
// help (it just swaps the vectors).
//
// But look at the anti-diagonals i + j = t:
//
//   j  3 | 3 4 5 6           every dependence goes from one diagonal to
//      2 | 2 3 4 5           the next: (1, 0) and (0, 1) both add 1 to
//      1 | 1 2 3 4           i + j. The points of one diagonal do not
//      0 | 0 1 2 3           depend on each other: they can all run at
//        +--------- i        once. Run the diagonals in order, t = 0, 1,
//          0 1 2 3           2, ..., each one in parallel: a wavefront.
//
// 2. THE TIME VECTOR (LAMPORT'S HYPERPLANE METHOD)
// ------------------------------------------------
// In general pick a *time vector* pi and run point x at time pi . x. A
// dependence d goes from time pi . x to pi . x + pi . d, so the schedule is
// legal and the points of one time are independent exactly when
//
//   pi . d >= 1     for every dependence vector d
//
// With directions instead of distances, the same as interval arithmetic:
// the smallest possible value of pi . d must be at least 1. Here pi is all
// ones, (1, 1) or (1, 1, 1), Lamport's classic choice; it works when
// every entry is >= 0 ('=' or '<') and some entry >= 1, which is every
// lexicographically positive d without negative entries. A d like (1, -1)
// needs a pi such as (2, 1); finding the best pi is an integer program
// (Feautrier's scheduling), not done here.
//
// 3. FROM pi TO A UNIMODULAR MATRIX
// ---------------------------------
// The outermost new loop runs over the time t = pi . x: pi is the first row
// of T. The other rows only have to make T unimodular. If some pi_k = 1,
// the unit rows e_m for every m != k do:
//
//   pi = (1, 1):     T = | 1 1 |      (k = 1: keep e_0)        det -1
//                        | 1 0 |
//
//   pi = (1, 1, 1):  T = | 1 1 1 |                              det  1
//                        | 1 0 0 |
//                        | 0 1 0 |
//
// (Expand the determinant along column k: only pi_k = 1 survives.) Any pi
// whose entries have gcd 1 can be completed, with the extended Euclid
// algorithm; pi = (1, 1, ...) is the easy case.
//
// Then T d has first entry pi . d >= 1 for every d: T is legal
// (UnimodularTransform.h, section 2), and the dependences are all carried
// by the new outer loop. The inner loops carry none: they are parallel.
// The pass marks them with the loop metadata `llvm.loop.parallel`
// (a name of this project; LLVM's own form needs access groups).
//
// 4. WHEN NOT TO
// --------------
//   * The innermost loop already carries no dependence: it is parallel
//     as is, e.g. (1, -1), carried by the outer loop. Skewing would only
//     make the bounds worse. The pass leaves the nest alone.
//   * There is no dependence at all: every loop is parallel.
//   * pi . d >= 1 fails for (1, ..., 1) (section 2).
//
// 5. THE PRICE
// ------------
//   * The new inner loops have varying trip counts (the diagonals grow,
//     then shrink) and max/min bounds.
//   * Running them in parallel needs a barrier between times, which pays
//     off only for large iteration spaces: this is how GPUs and OpenMP
//     codes run dynamic programming (edit distance, Smith-Waterman) and
//     Gauss-Seidel sweeps.
//   * Along a diagonal, A[i][t - i] walks memory with stride
//     (row length - 1): parallel, but not consecutive. A vectorizer gets
//     gathers instead of plain vector loads (layer 8).
//
// References:
//   * L. Lamport. The Parallel Execution of DO Loops. CACM, 1974.
//   * M. Wolf, M. Lam. A Loop Transformation Theory and an Algorithm to
//     Maximize Parallelism. IEEE TPDS, 1991.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_UNIMODULAR_TRANSFORMS_WAVEFRONT_H
#define COMPALGO_UNIMODULAR_TRANSFORMS_WAVEFRONT_H

#include "llvm/IR/PassManager.h"

namespace compalgo {

/// Skews and interchanges loop nests whose innermost loop carries a
/// dependence, so that only the outermost loop does.
class WavefrontPass : public llvm::OptionalPassInfoMixin<WavefrontPass> {
public:
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_UNIMODULAR_TRANSFORMS_WAVEFRONT_H
