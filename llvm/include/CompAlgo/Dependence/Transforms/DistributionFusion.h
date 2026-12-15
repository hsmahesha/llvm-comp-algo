//===- DistributionFusion.h - Splitting and merging loops -------*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Loop distribution (fission) splits one loop into several; loop fusion
// merges adjacent loops into one. They undo each other, and both are legal
// only if the dependences (Dependences.h) still go forward. LLVM's versions
// are loop-distribute (LoopDistribute.cpp) and loop-fusion (LoopFuse.cpp).
//
// 1. DISTRIBUTION: WHY
// --------------------
//   for (i = 1; i < n; i++) {          for (i = 1; i < n; i++)
//     A[i] = A[i - 1] + 1;    // S1      A[i] = A[i - 1] + 1;
//     B[i] = C[i] * 2;        // S2  =>  for (i = 1; i < n; i++)
//   }                                    B[i] = C[i] * 2;
//
// S1 depends on itself across iterations (a recurrence); S2 does not. In
// one loop the recurrence stops the whole loop from being vectorized
// (layer 8). Split, the second loop vectorizes. This is the main use of
// distribution in LLVM. Others: smaller loops that fit the cache or the
// registers, and loops that match a library call (memset, memcpy).
//
// 2. DISTRIBUTION: THE DEPENDENCE GRAPH AND ITS SCCS
// --------------------------------------------------
// Draw a graph: a node for each load and store of the loop, an edge for
// each dependence (source to sink, loop carried or not). Running loop P
// entirely before loop Q is legal if no dependence goes from Q back to P.
// So:
//
//   * accesses on a cycle of dependences must stay in one loop: they form
//     a strongly connected component (layer 0's SCC.h);
//   * the SCCs, in a topological order of the condensed graph, can each
//     get their own loop, run one after another.
//
// That is Allen and Kennedy's algorithm. The order chosen here among SCCs
// that do not depend on each other is program order.
//
// 3. DISTRIBUTION: VALUES BETWEEN STATEMENTS
// ------------------------------------------
// In `t = A[i]; B[i] = t;` the store needs the loaded value of the same
// iteration. In two loops it would need a temporary array to carry t from
// one loop to the other (*scalar expansion*). That is not done here:
// instead a load and every access that uses its value are joined by edges
// both ways, so they end up in one SCC. Then:
//
//   * an SCC without a store (a load nobody stores from) is not worth a
//     loop: it joins the next SCC in the order, which is always legal
//     (nothing can lie between them);
//   * address computations and arithmetic are copied into every loop that
//     needs them, and deleted where they are not needed.
//
// 4. DISTRIBUTION: THE TRANSFORMATION
// -----------------------------------
// With k groups, the loop is cloned k - 1 times; the copies are chained,
// each one's exit going to the next one's new preheader, the last one's to
// the old exit. Copy number g keeps the loads and stores of group g and
// deletes the others; then dead arithmetic is removed.
//
// 5. FUSION: WHY AND WHEN
// -----------------------
//   for (i = 0; i < n; i++)              for (i = 0; i < n; i++) {
//     A[i] = B[i] + 1;          =>         A[i] = B[i] + 1;
//   for (i = 0; i < n; i++)                C[i] = A[i] * 2;
//     C[i] = A[i] * 2;                   }
//
// One loop instead of two: less loop overhead, and A[i] is reused while
// still in the cache (or a register). Two adjacent loops can be fused if:
//
//   * they run the same iterations: the same {start, +, step} and the
//     same trip count (mini-SCEV), and nothing runs between them;
//   * no dependence is *fusion preventing*. In the original, every
//     instance of the first loop's body runs before every instance of the
//     second's. In the fused loop, a first-loop access at iteration k runs
//     before a second-loop access at iteration k' only if k <= k'. So a
//     dependence from the second body back to the first (distance < 0
//     between them) would be reversed:
//
//       for (i...) A[i] = ...;         fused: iteration i reads A[i + 1]
//       for (i...) ... = A[i + 1];     before iteration i + 1 writes it
//
// The test asks Dependences.h to treat the two loops as one (its section
// 9) and looks for a dependence whose source is in the second loop and
// whose sink is in the first.
//
// 6. FUSION: THE TRANSFORMATION
// -----------------------------
// The second loop's body is moved to the end of the first's, its IV
// replaced by the first loop's IV (they have the same values), the first
// loop's exit goes to the second's exit, and the empty second loop is
// deleted.
//
// 7. DISTRIBUTION AND FUSION TOGETHER
// -----------------------------------
// Each undoes the other, so compilers decide with a goal: distribute to
// vectorize or to fit in the cache, fuse to reuse data. Here each pass
// does the most it can: distribution into as many loops as legal, fusion
// of every legal adjacent pair. A real pipeline (and LLVM's passes) asks a
// cost model first.
//
// 8. LIMITATIONS
// --------------
//   * Innermost loops only, with a preheader, one exit block without phis,
//     and a known trip count; no value defined in the loop used after it.
//   * Distribution: only the exit test branches (no if inside the loop);
//     only simple loads and stores, no calls.
//   * Fusion: two-block loops (a header with the IV and the exit test, and
//     a body), next to each other: the first loop's exit is the second's
//     preheader, and holds nothing but a branch.
//
// References:
//   * R. Allen, K. Kennedy. Optimizing Compilers for Modern Architectures,
//     chapter 2.4 (loop distribution) and 8.6 (loop fusion).
//   * K. Kennedy, K. McKinley. Maximizing Loop Parallelism and Improving
//     Data Locality via Loop Fusion and Distribution. LCPC 1993.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_DEPENDENCE_TRANSFORMS_DISTRIBUTIONFUSION_H
#define COMPALGO_DEPENDENCE_TRANSFORMS_DISTRIBUTIONFUSION_H

#include "llvm/IR/PassManager.h"

namespace compalgo {

/// Splits every innermost loop into one loop per group of dependent
/// accesses (sections 1 to 4): `opt -passes=distribute-loops`.
class LoopDistributionPass
    : public llvm::OptionalPassInfoMixin<LoopDistributionPass> {
public:
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

/// Merges adjacent loops that run the same iterations, when no dependence
/// prevents it (sections 5 and 6): `opt -passes=fuse-loops`.
class LoopFusionPass : public llvm::OptionalPassInfoMixin<LoopFusionPass> {
public:
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_DEPENDENCE_TRANSFORMS_DISTRIBUTIONFUSION_H
