//===- CriticalEdgeSplitting.h - Split critical CFG edges -------*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Critical edge splitting: give every critical edge of the CFG its own
// block, so that code can be placed "on the edge".
//
// This lesson needs only the CFG. It is a transform, like SSA construction
// (SSAConstruction.h), but it changes the shape of the CFG rather than the
// instructions; the phis of SSA form must be kept correct along the way.
//
// 1. WHAT IS A CRITICAL EDGE?
// ---------------------------
// An edge P -> S is *critical* when P has more than one successor and S has
// more than one predecessor:
//
//        P     Q                 P            Q
//       / \   /                 / \          /
//      /   \ /                 /   N        /
//     X     S          ->     X     \      /
//                                    \    /
//                                      S
//
// P -> S is critical: P also goes to X, and S is also reached from Q.
// Splitting it inserts a new block N that does nothing but jump to S.
//
// The edge count matters, not the number of distinct blocks: a `switch` in
// P with two cases that both jump to S gives two edges P -> S, both
// critical, and each gets its own new block.
//
// 2. WHY SPLIT THEM?
// ------------------
// Many algorithms want to run some code exactly when control goes along a
// particular edge P -> S. There are only two places to put it, and for a
// critical edge both are wrong:
//
//   * At the end of P: it also runs when P goes to its other successors.
//   * At the start of S: it also runs when S is entered from other blocks.
//
// After splitting, the new block N runs exactly on that edge.
//
// Who needs this:
//   * Leaving SSA (out-of-SSA, a later backend topic): a phi
//     `x = phi [v, P], ...` becomes a copy `x = v` on the edge P -> S.
//     Example, the "lost copy" problem:
//
//       loop: %i = phi i32 [ 0, %entry ], [ %i.next, %loop ]
//             %i.next = add i32 %i, 1
//             br i1 %c, label %loop, label %exit
//       exit: use %i
//
//     loop -> loop is critical (loop has two successors, and two
//     predecessors: entry and itself). Putting the copy `i = i.next` at the
//     end of loop also runs it on the way to exit, which then sees the new
//     value of i instead of the old one. Split the edge and put the copy
//     in the new block.
//   * Partial redundancy elimination and code motion (later layers) insert
//     computations on edges.
//   * Edge profiling and instrumentation count how often each edge runs.
//
// 3. THE ALGORITHM
// ----------------
//   1. Collect the critical edges: for every block P with at least two
//      successors, every successor slot whose target S has at least two
//      predecessor edges.
//   2. Split each collected edge P -> S:
//        a. Create a new block N containing only `br label %S`.
//        b. Point that successor slot of P's terminator at N.
//        c. In every phi of S, the entry for P now comes from N: change one
//           incoming block P to N. (With several edges P -> S, the phi has
//           one entry per edge, all with the same value; each split takes
//           over one of them.)
//
// Collecting first is safe: splitting P -> S does not change the number of
// successors of any block or the number of predecessors of any old block
// (S trades P for N), so no other edge stops or starts being critical.
//
// Cost: O(number of edges + phis touched). One new block per critical edge.
//
// Which edges cannot be split? Edges out of `indirectbr` (the jump goes to
// an address taken with `blockaddress`, which cannot be redirected to a new
// block), and edges into exception-handling blocks (a landing pad must be
// reached directly from its `invoke`). This lesson splits edges out of
// `br` and `switch` only, which covers ordinary control flow.
//
// 4. WORKED EXAMPLE
// -----------------
//   entry: br i1 %c, label %then, label %join
//   then:  br label %join
//   join:  %x = phi i32 [ 1, %entry ], [ 2, %then ]
//          ret i32 %x
//
//   Edge          P has >1 succ?   S has >1 pred?   critical?
//   entry->then   yes              no (entry only)  no
//   entry->join   yes              yes              yes
//   then->join    no               yes              no
//
// Splitting entry -> join gives:
//
//   entry:                 br i1 %c, label %then, label %entry.join_crit_edge
//   entry.join_crit_edge:  br label %join
//   then:                  br label %join
//   join:                  %x = phi i32 [ 1, %entry.join_crit_edge ],
//                                       [ 2, %then ]
//
// Now "the edge from entry to join" is a block of its own, where code can
// go. The phi's value from that edge is unchanged; only its block changed.
//
// 5. WHAT HAPPENS TO DOMINATORS?
// ------------------------------
// The new block N has a single predecessor, P, so idom(N) = P. The idom of
// S does not change: every path into S that used P -> S now goes
// P -> N -> S, so the old blocks dominating S are the same as before. N
// itself does not dominate S: S has other incoming edges, so N is on only
// some of the paths into S. And N dominates no block but itself.
//
// Updating a dominator tree after a split is therefore cheap, which is why
// LLVM passes often split edges and update the tree on the fly instead of
// recomputing it. This pass keeps it simple: it reports that all analyses
// must be recomputed.
//
// 6. INTERVIEW NOTES
// ------------------
// Key facts:
//   * Critical edge: source has several successors, target has several
//     predecessors. Count edges, not distinct blocks.
//   * Splitting adds a block containing just a jump; the phis in the target
//     must name the new block instead of the source.
//   * Needed to place code on an edge: out-of-SSA copies, PRE, edge
//     profiling.
//   * idom(new block) = source; idom(target) is unchanged.
//
// Questions you may be asked:
//   * "What is a critical edge and why does it matter?" Sections 1 and 2.
//   * "What is the lost-copy problem?" The example in section 2.
//   * "Split this edge by hand; what happens to the phis?" Section 4.
//   * "Can every edge be split?" No: indirectbr edges and edges into EH
//     landing pads (section 3).
//   * "Does splitting change the dominator tree much?" No (section 5).
//
// Common mistakes:
//   * Forgetting to update the phis in the target block, which then name a
//     block that is no longer a predecessor (the IR verifier rejects it).
//   * Updating *every* phi entry for P when P has several edges to S; each
//     split takes over exactly one entry.
//   * Counting distinct predecessor blocks instead of edges.
//   * Collecting edges while splitting and splitting the new edges again.
//
// REFERENCES
// ----------
//   * Cooper, Torczon. "Engineering a Compiler", chapter on SSA form (out of
//     SSA: the lost-copy and swap problems).
//   * P. Briggs, K. D. Cooper, T. J. Harvey, L. T. Simpson. "Practical
//     Improvements to the Construction and Destruction of Static Single
//     Assignment Form". Software: Practice and Experience 28(8), 1998.
//   * LLVM: llvm/lib/Transforms/Utils/BreakCriticalEdges.cpp
//     (`opt -passes=break-crit-edges`) and llvm::isCriticalEdge in
//     llvm/lib/Analysis/CFG.cpp.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_FOUNDATIONS_TRANSFORMS_CRITICALEDGESPLITTING_H
#define COMPALGO_FOUNDATIONS_TRANSFORMS_CRITICALEDGESPLITTING_H

#include "llvm/IR/PassManager.h"

namespace llvm {
class Function;
} // namespace llvm

namespace compalgo {

/// Splits every critical edge out of a `br` or `switch`:
/// `opt -passes=split-critical-edges`.
class CriticalEdgeSplittingPass
    : public llvm::OptionalPassInfoMixin<CriticalEdgeSplittingPass> {
public:
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_FOUNDATIONS_TRANSFORMS_CRITICALEDGESPLITTING_H
