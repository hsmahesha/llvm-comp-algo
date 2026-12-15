//===- LoopVectorizer.h - Loop vectorization --------------------*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Loop vectorization: run 4 iterations of an innermost loop at once, with
// SIMD instructions on <4 x T> vectors, and finish the last few iterations
// with the original scalar loop. LLVM's version is loop-vectorize
// (LoopVectorize.cpp, with VPlan). Here: no cost model, the vectorization
// factor (VF) is always 4.
//
// 1. THE IDEA
// -----------
// Unrolling (Unrolling.h) gives four copies of the body side by side:
//
//   A[i]     = B[i]     + 1;
//   A[i + 1] = B[i + 1] + 1;         one vector statement:
//   A[i + 2] = B[i + 2] + 1;    =>   A[i:i+4] = B[i:i+4] + <1, 1, 1, 1>
//   A[i + 3] = B[i + 3] + 1;
//
// The vectorizer goes straight to the right-hand side: every instruction
// of the body becomes its vector version, *widened*, and the IV steps by 4.
// That runs each statement for 4 iterations before the next statement:
// a reordering, so it needs the dependence test of section 2.
//
// 2. LEGALITY: DEPENDENCES
// ------------------------
// Dependences inside one iteration (loop independent) keep their order:
// the statements stay in program order. For a dependence carried by the
// loop, from iteration k to k + d:
//
//   * d >= 4: iterations k and k + d are never in the same vector
//     iteration, and vector iterations run in order. Legal.
//   * Lexically forward: the source statement comes before the sink in the
//     body. All 4 lanes of the source run before any lane of the sink.
//     Legal, whatever d.
//
//       A[i + 1] = B[i];     // source        legal: the store of lanes
//       C[i] = A[i];         // sink          0..3 comes first
//
//   * Lexically backward with d < 4: the sink of lane j + d would run
//     before the source of lane j. ILLEGAL.
//
//       C[i] = A[i];         // sink          A[i + 1] would be read
//       A[i + 1] = B[i];     // source        before lane i writes it
//
// A confused dependence (unknown aliasing) is illegal here. LLVM instead
// adds *runtime checks*: compare the address ranges of the arrays before
// the loop, and run the vector loop only if they do not overlap.
//
// 3. LEGALITY: WHAT CAN BE WIDENED
// --------------------------------
// Each value of the body is either:
//
//   * uniform: the same in all 4 lanes (loop invariants, and what is
//     computed only from them). Kept scalar; *splat* into a vector
//     (<x, x, x, x>) when a vector needs it;
//   * per lane: a <4 x T> vector. The IV itself is <i, i+1, i+2, i+3>.
//
// Memory accesses must be:
//   * consecutive: the address is &A[...][i + c], the IV (plus a uniform)
//     in the last index, one element per iteration. One vector load or
//     store at the lane 0 address &A[...][i + c] does all 4 lanes;
//   * or a load from a uniform address: one scalar load, splat.
// Anything else (A[2*i], A[B[i]]) would need gathers and scatters, or
// strided accesses: not done here. A store to a uniform address is
// refused too. The body must be one block: an `if` inside the loop needs
// *if-conversion* into selects and masked loads and stores (named only).
// No calls.
//
// 4. REDUCTIONS
// -------------
//   s = 0;
//   for (i = 0; i < n; i++)
//     s += A[i];
//
// The header phi of s is a loop-carried scalar cycle: lane 1 needs lane
// 0's s. But + is associative and commutative, so the sum can be computed
// in another order: keep 4 partial sums, one per lane, in a vector phi
// that starts at <s0, 0, 0, 0> (0 is the *identity* of +), add a vector of
// 4 elements per vector iteration, and after the loop add the 4 lanes
// together (a *horizontal reduction*, llvm.vector.reduce.add). Only an
// integer add is recognized here: a phi whose only use is
// `s.next = add s, x`, with s.next used only by the phi. Other operations
// work the same with their identity (mul 1, and -1, or 0, min/max the
// start value). Float addition is not associative ((a + b) + c can differ
// from a + (b + c) in the last bits): LLVM vectorizes it only with
// fast-math flags that allow reassociation. Any other header phi refuses
// vectorization: e.g. a prefix sum (A[i] = s += B[i]) uses every partial
// sum, which is a *scan*, not a reduction.
//
// 5. THE TRANSFORMATION
// ---------------------
//   preheader:      br vector.header
//   vector.header:  %i.vec.iv = phi [Start, preheader], [+4, vector.body]
//                   leave to middle unless iteration i + 3 would still run
//   vector.body:    the widened body
//   middle:         horizontal reductions; br header
//   header, body:   the original loop, now the *scalar epilogue*: its phis
//                   start where the vector loop stopped
//
// The vector loop's test is the original exit test applied to the last
// lane, i + 3 (for `i != n`, unsigned `i + 3 >= n`). Leaving early is
// always safe: the scalar loop runs whatever is left. With n = 10, the
// vector loop runs i = 0 and 4, and the scalar loop i = 8 and 9. Values used
// after the loop still come from the original loop.
//
// 6. LIMITATIONS
// --------------
//   * Innermost two-block loops; the exit test in the header compares the
//     IV phi (step 1, counting up) with a loop-invariant bound.
//   * Section 3's accesses only; integers, floats and their compares.
//   * Arithmetic as if nothing wraps (i + 3 must not overflow).
//
// References:
//   * R. Allen, K. Kennedy. Automatic Translation of Fortran Programs to
//     Vector Form. TOPLAS 1987.
//   * D. Nuzman, I. Rosen, A. Zaks. Auto-vectorization of Interleaved Data
//     for SIMD. PLDI 2006.
//   * LLVM documentation, "Auto-Vectorization in LLVM".
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_VECTORIZATION_TRANSFORMS_LOOPVECTORIZER_H
#define COMPALGO_VECTORIZATION_TRANSFORMS_LOOPVECTORIZER_H

#include "llvm/IR/PassManager.h"

namespace compalgo {

/// Vectorizes every legal innermost loop by 4, with a scalar epilogue:
/// `opt -passes=vectorize-loops`.
class LoopVectorizerPass
    : public llvm::OptionalPassInfoMixin<LoopVectorizerPass> {
public:
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_VECTORIZATION_TRANSFORMS_LOOPVECTORIZER_H
