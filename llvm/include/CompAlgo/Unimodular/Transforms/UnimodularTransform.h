//===- UnimodularTransform.h - Loop nests transformed by a matrix -*- C++ -*-=//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Apply a unimodular matrix T (IntMatrix.h) to a perfect loop nest: check
// that it is legal, compute the new loop bounds, and generate the new nest.
// Interchange, reversal, skewing and any product of them are one pass with
// different matrices:
//
//   opt -passes='unimodular-transform<0 1;1 0>'     interchange
//   opt -passes='unimodular-transform<1 0;1 1>'     skew j by i
//
// 1. THE STEPS
// ------------
//   1. T must be unimodular (IntMatrix.h, section 2).
//   2. Legality: every dependence vector d must stay lexicographically
//      positive as T d (section 2).
//   3. New bounds: the constraints of the iteration space, rewritten in
//      y = T x, then Fourier-Motzkin (section 3).
//   4. New nest: loops over y with those bounds; the body recomputes
//      x = T^-1 y and runs unchanged (section 4).
//
// 2. LEGALITY: T d MUST STAY LEXICOGRAPHICALLY POSITIVE
// -----------------------------------------------------
// A dependence goes from iteration x to iteration x + d, and d is
// lexicographically positive: the source runs first. After the
// transformation they run at T x and T (x + d) = T x + T d. The source
// still runs first exactly when T d is lexicographically positive. So
//
//   T is legal  <=>  T d >lex 0 for every dependence vector d
//
// (or T d = 0: a loop-independent dependence, whose order is the body's).
// With distances this is arithmetic. Directions are ranges: '<' is
// [1, +inf), '=' is [0, 0], '>' is (-inf, -1], '*' anything. Each entry of
// T d is then a sum of ranges times constants: *interval arithmetic*. The
// first entry must be surely positive, or surely zero and the rest
// positive. (Wolf and Lam check direction vectors this way.)
//
//   d = (1, -1), interchange:  T d = (-1, 1)    illegal (layer 7)
//   d = (1, -1), skew j by i:  T d = (1, 0)     legal
//   then interchange:          (0, 1)           legal: skew first, then
//                                               interchange is legal
//
// 3. NEW BOUNDS
// -------------
// The iteration space is { x : C x + c >= 0 } (IterationSpace.h). With
// x = T^-1 y it is { y : (C T^-1) y + c >= 0 }: the same constraints, each
// row of coefficients multiplied by T^-1. Fourier-Motzkin on these gives
// the loops over y, outermost first:
//
//   skew j by i of 1 <= i <= 98, 0 <= j <= 98:   y = (i, i + j)
//   constraints  1 <= y1 <= 98,  0 <= y2 - y1 <= 98
//   loops        y1 from 1 to 98
//                y2 from y1 to y1 + 98       (the bounds lean)
//
// Bounds can be max/min of several expressions and need ceil/floor when a
// coefficient is not 1. Reversal gives y = -x: the bounds change sign.
// Fourier-Motzkin does not drop redundant bounds: interchanging the
// triangle 0 <= j <= i gives i from max(0, j), although j >= 0 already.
// Removing them needs a test per bound (another FM run, or an LP); real
// code generators do it, this one does not.
//
// 4. THE NEW NEST
// ---------------
// The old loops are replaced by new ones: for each level, a block computing
// the bounds (smax/smin of the lower and upper bound expressions, with
// floor and ceil divisions), a header with the new IV and the test
// `y > upper`, and a latch adding 1. The innermost body starts with
// x = T^-1 y, the old IVs as expressions of the new ones, and then runs
// the old body's instructions, moved unchanged. This is what polyhedral
// code generators (CLooG, isl) do in general.
//
// 5. LIMITATIONS
// --------------
//   * Perfect nests: the loops above the innermost hold only their IV, its
//     exit test, and side-effect-free bound computations; one exit block
//     without phis.
//   * The innermost loop: one header phi, a straight-line body, nothing
//     used after the nest.
//   * Symbols in bounds are sign-extended to the IV type.
//
// References:
//   * M. Wolf, M. Lam. A Loop Transformation Theory and an Algorithm to
//     Maximize Parallelism. IEEE TPDS, 1991.
//   * U. Banerjee. Unimodular Transformations of Double Loops. LCPC 1990.
//   * C. Bastoul. Code Generation in the Polyhedral Model Is Easier Than You
//     Think. PACT 2004 (CLooG).
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_UNIMODULAR_TRANSFORMS_UNIMODULARTRANSFORM_H
#define COMPALGO_UNIMODULAR_TRANSFORMS_UNIMODULARTRANSFORM_H

#include "CompAlgo/Unimodular/Analysis/IntMatrix.h"
#include "llvm/IR/PassManager.h"
#include <string>

namespace llvm {
class BasicBlock;
} // namespace llvm

namespace compalgo {

struct LoopNest;
class InductionVariables;

/// Section 2: is \p T legal for the dependences of \p N?
bool isLegalTransform(const LoopNest &N, const IntMatrix &T);

/// Sections 3 and 4: replaces the nest \p N by its transformation by \p T.
/// Returns false, with the reason in \p Why, if \p N's shape is not
/// handled (section 5). Does not check legality. \p NewLatches, if given,
/// receives the new loops' latches, outermost first.
bool transformNest(
    const LoopNest &N, const IntMatrix &T, const InductionVariables &IV,
    std::string &Why,
    llvm::SmallVectorImpl<llvm::BasicBlock *> *NewLatches = nullptr);

/// Applies \p T to every perfect nest of its depth where it is legal:
/// `opt -passes='unimodular-transform<1 0;1 1>'`.
class UnimodularTransformPass
    : public llvm::OptionalPassInfoMixin<UnimodularTransformPass> {
  IntMatrix T;

public:
  explicit UnimodularTransformPass(IntMatrix T) : T(std::move(T)) {}
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_UNIMODULAR_TRANSFORMS_UNIMODULARTRANSFORM_H
