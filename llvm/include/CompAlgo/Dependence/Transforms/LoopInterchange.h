//===- LoopInterchange.h - Swapping two nested loops -------------*- C++
//-*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Loop interchange: swap an outer loop and the loop inside it, when the
// dependences allow it (Dependences.h) and the inner loop would then walk
// memory with stride 1. LLVM's version is loop-interchange
// (LoopInterchange.cpp).
//
// 1. WHY INTERCHANGE
// ------------------
// C arrays are row-major: A[i][j] and A[i][j + 1] are neighbours in
// memory, A[i][j] and A[i + 1][j] are a whole row apart.
//
//   for (j = 0; j < M; j++)            for (i = 0; i < N; i++)
//     for (i = 0; i < N; i++)    =>      for (j = 0; j < M; j++)
//       A[i][j] += 1;                      A[i][j] += 1;
//
// On the left the inner loop jumps a row on every iteration: every access
// may miss in the cache. On the right it reads consecutive elements: one
// cache line serves many iterations, and the loop can be vectorized
// (layer 8). Interchange can also move a loop-carried dependence outward,
// leaving an inner loop whose iterations are independent, or inward, for
// a parallel outer loop.
//
// 2. LEGALITY: PERMUTING DIRECTION VECTORS
// ----------------------------------------
// Interchanging two loops runs the same instances in another order. Every
// dependence must still have its source before its sink: its direction
// vector, with the two entries swapped, must stay lexicographically
// positive (its first entry that is not '=' must be '<').
//
//   (=, <)  ->  (<, =)   legal
//   (<, =)  ->  (=, <)   legal
//   (<, <)  ->  (<, <)   legal
//   (<, >)  ->  (>, <)   ILLEGAL: the sink would run before its source
//
// The illegal one is A[i][j] = A[i - 1][j + 1]: distance (1, -1). After
// interchange, the read of A[i - 1][j + 1] would happen before iteration
// (i - 1, j + 1) wrote it. A '*' that could become the first entry might
// be a '>': it is illegal too, as is any confused dependence.
//
// 3. PROFITABILITY: STRIDE 1 INNERMOST
// ------------------------------------
// The rule of section 1: count the accesses whose last subscript (the
// contiguous dimension) uses the outer IV and not the inner one. Those
// become stride 1 after interchange. Subtract the accesses for which the
// opposite holds, which would lose it. Interchange if the count is
// positive. LLVM's pass uses a cache model (CacheCost.h) that counts cache
// lines touched per loop order; this is the same idea, much cruder.
//
// 4. THE TRANSFORMATION: SWAPPING WHAT THE LOOPS COUNT
// ----------------------------------------------------
// For a *perfect nest* (nothing between the two loops but their own
// induction variables) with *rectangular* bounds (the inner bounds do not
// depend on the outer IV), the CFG does not need to change. Only what each
// loop counts changes:
//
//   for (i = Si; i != Ni; i += Ti)       for (a = Sj; a != Nj; a += Tj)
//     for (j = Sj; j != Nj; j += Tj)       for (b = Si; b != Ni; b += Ti)
//       body(i, j)                            body(b, a)
//
// The outer loop's phi takes the inner one's start, step and exit test,
// and the other way round. Then, in the body, the uses of the two IVs are
// swapped. The outer loop now counts what j counted, the inner loop what
// i counted: the same instances, in the interchanged order.
// (The pass also swaps the IVs' names, so the IR reads like the right.)
//
// LLVM instead moves the loops: it rewires the branches so that the inner
// loop's header and latch surround the outer ones. That handles more
// shapes (reductions, instructions between the loops, LCSSA phis) at the
// cost of much more code.
//
// 5. TILING (EXPLAINED, NOT DONE HERE)
// ------------------------------------
// When neither order is good (matrix multiply reads one array by rows and
// another by columns), *tiling* works on blocks that fit in the cache. It
// is *strip-mining* (splitting one loop into a loop over blocks and a loop
// within a block) followed by interchange:
//
//   for (i = 0; i < N; i++)            for (ii = 0; ii < N; ii += B)
//     for (j = 0; j < N; j++)            for (jj = 0; jj < N; jj += B)
//       body(i, j)                  =>      for (i = ii; i < ii + B; i++)
//                                             for (j = jj; j < jj + B; j++)
//                                               body(i, j)
//
// Strip-mining is always legal; the interchange that moves jj outside i
// is legal by the test of section 2. The loops with bounds that depend on
// ii and jj are exactly what section 4's trick does not handle.
//
// 6. LIMITATIONS
// --------------
//   * Only pairs of an outer loop and its one inner loop, which has no loop
//     inside it.
//   * Perfect, rectangular nests: one phi per header, an IV `add phi, C`
//     used only by its phi and the exit test, the exit test in the header
//     of both loops or in the latch of both, and starts and bounds that
//     are constants or defined before the nest.
//   * No calls or other memory operations besides simple loads and stores.
//   * The IVs must not be used after the nest.
//
// References:
//   * R. Allen, K. Kennedy. Optimizing Compilers for Modern Architectures,
//     chapter 5.2 (loop interchange) and 9.3 (tiling).
//   * M. Wolf, M. Lam. A Data Locality Optimizing Algorithm. PLDI 1991.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_DEPENDENCE_TRANSFORMS_LOOPINTERCHANGE_H
#define COMPALGO_DEPENDENCE_TRANSFORMS_LOOPINTERCHANGE_H

#include "llvm/IR/PassManager.h"

namespace compalgo {

/// Interchanges every perfect pair of loops where it is legal and makes
/// more accesses stride 1: `opt -passes=interchange-loops`.
class LoopInterchangePass
    : public llvm::OptionalPassInfoMixin<LoopInterchangePass> {
public:
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_DEPENDENCE_TRANSFORMS_LOOPINTERCHANGE_H
