//===- DominatorsCHK.h - Cooper-Harvey-Kennedy dominators -------*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Dominators with the Cooper-Harvey-Kennedy (CHK) algorithm, "A Simple, Fast
// Dominance Algorithm".
//
// This is part 2 of 2. Part 1, DominatorsIterative.h, defines dominance,
// the immediate dominator (idom) and the dominator tree, and computes them by
// iterating the dominator equation over bit-vector sets. Read it first; this
// file only explains what changes.
//
// 1. THE STARTING POINT
// ---------------------
// Part 1 solves
//
//   Dom(N) = {N}  U  (intersection of Dom(P) over all predecessors P)
//
// by visiting the blocks in reverse postorder (RPO) until nothing changes.
// It works, but every block stores a whole set (O(N^2) memory in total),
// and every visit intersects whole sets.
//
// 2. THE KEY OBSERVATION: THE SETS ARE TREE PATHS
// -----------------------------------------------
// Dom(N) is exactly the path from the entry to N in the dominator tree
// (part 1, section 1). So we never need to store the sets: storing idom(N)
// for every block stores the tree, and Dom(N) can be read off by walking up
// from N:
//
//   Dom(N) = { N, idom(N), idom(idom(N)), ..., entry }
//
// That is one number per block instead of a whole set.
//
// 3. INTERSECTION BECOMES "WALK UP UNTIL YOU MEET"
// ------------------------------------------------
// The equation intersects the sets of N's predecessors. With sets stored as
// tree paths, the intersection of two of them is easy to picture: two paths
// from the root, entry -> ... -> P1 and entry -> ... -> P2, share their
// beginning and split at some node. The shared part is their intersection,
// and the node where they split is the *nearest common ancestor* of P1 and
// P2 in the tree. So
//
//   Dom(P1) n Dom(P2) = Dom(nearest common ancestor of P1 and P2)
//
// and the equation becomes
//
//   idom(N) = nearest common ancestor of all of N's predecessors.
//
// To find the nearest common ancestor, put one finger on P1 and one on P2,
// and keep moving a finger up to its node's idom until both fingers are on
// the same node. The only question is which finger to move.
//
// 4. WHICH FINGER TO MOVE: RPO NUMBERS
// ------------------------------------
// Number the blocks 0, 1, 2, ... in reverse postorder, as in part 1. A
// block's dominator always comes before it in RPO, so in the tree every
// ancestor has a *smaller* number than its descendants. Therefore:
//
//   the finger on the larger number cannot be on a common ancestor of the
//   other finger's node (an ancestor would have the smaller number), so
//   move that finger up.
//
//   intersect(F1, F2):
//     while F1 != F2:
//       while F1 > F2: F1 = idom(F1)
//       while F2 > F1: F2 = idom(F2)
//     return F1
//
// (The paper numbers blocks in postorder instead, where ancestors have
// *larger* numbers, so its comparisons are the other way round. It is the
// same algorithm.)
//
// 5. THE ALGORITHM
// ----------------
// The iteration is the same as in part 1, with idoms in place of sets:
//
//   idom(entry) = entry; every other idom = undefined.
//   repeat until a pass changes nothing:
//     for each block N except the entry, in RPO:
//       NewIDom = undefined
//       for each predecessor P of N whose idom is already defined:
//         NewIDom = (NewIDom is undefined) ? P : intersect(P, NewIDom)
//       if idom(N) != NewIDom: idom(N) = NewIDom; changed
//
// "undefined" plays the role of the ALL set of part 1: a predecessor that
// has not been processed yet (it is reached through a back edge) is simply
// skipped, just as intersecting with ALL changed nothing. A block always
// has at least one predecessor that comes earlier in RPO (the block's DFS
// parent), so NewIDom is always defined. (The entry's idom is set to the
// entry itself only to mark it as defined; it is reported as having none.)
//
// In the code: numberBlocksInRPO(), solveIDoms() and intersect().
//
// 6. WORKED EXAMPLE
// -----------------
// The same CFG as in part 1, `do { if (p) b(); else c(); } while (q);`:
//
//   entry -> a;  a -> b, c;  b -> d;  c -> d;  d -> a, exit
//
//   RPO numbers: entry 0, a 1, c 2, b 3, d 4, exit 5.
//
//   Pass 1 (in RPO):
//     a:    preds entry, d. d is undefined: skip. idom(a) = entry
//     c:    pred a.                                idom(c) = a
//     b:    pred a.                                idom(b) = a
//     d:    preds b, c. Start with b (3); intersect(c, b):
//             fingers 2 and 3: move 3 up to idom(b) = a (1)
//             fingers 2 and 1: move 2 up to idom(c) = a (1)
//             both on a                            idom(d) = a
//     exit: pred d.                                idom(exit) = d
//
//   Pass 2:
//     a:    preds entry, d, both defined now. intersect(d, entry):
//             fingers 4 and 0: move 4 up to a (1), then to entry (0)
//             both on entry                        idom(a) = entry
//     c, b, d, exit: same as pass 1.                     -> fixed point
//
// Same result as part 1, without a single set.
//
// 7. INTERVIEW NOTES
// ------------------
// Key facts:
//   * CHK is the iterative dominator algorithm with Dom(N) stored as idom(N)
//     (a tree) and set intersection done by walking up the tree.
//   * The walk compares RPO (or postorder) numbers because a dominator
//     always comes before the blocks it dominates in RPO.
//   * Memory O(N) instead of O(N^2). In the worst case a pass costs
//     O(N * E) (each of the E predecessor edges may walk up O(N) tree
//     levels), but in practice the walks are short; it is fast and simple,
//     which is why it is widely used and a favorite interview topic.
//
// Questions you may be asked:
//   * "Implement intersect() / explain the two-finger walk." Section 4.
//   * "Why process in RPO, and why skip undefined predecessors?" RPO means
//     every block has a processed predecessor (its DFS parent) when it is
//     visited; skipping undefined ones is the tree version of "intersect
//     with ALL" from part 1.
//   * "How does this relate to the dataflow version?" Same equation, same
//     iteration, same answer; only the representation differs.
//   * "What does LLVM use?" llvm::DominatorTree uses the Semi-NCA algorithm
//     (a relative of Lengauer-Tarjan), which is faster on very large CFGs.
//     Interviews rarely go there.
//
// Common mistakes:
//   * Moving the finger with the *smaller* RPO number. That finger may
//     already be on the common ancestor, and once it reaches the entry
//     (whose idom is itself) it stops moving while the other finger is
//     never moved: the loop never ends.
//   * Starting NewIDom from a predecessor whose idom is still undefined.
//   * Forgetting that the comparison flips between RPO and postorder
//     numbering.
//
// REFERENCES
// ----------
//   * K. D. Cooper, T. J. Harvey, K. Kennedy. "A Simple, Fast Dominance
//     Algorithm". Software Practice and Experience, 2001.
//   * Cooper, Torczon. "Engineering a Compiler", section on dominance.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_FOUNDATIONS_ANALYSIS_DOMINATORSCHK_H
#define COMPALGO_FOUNDATIONS_ANALYSIS_DOMINATORSCHK_H

#include "CompAlgo/Foundations/Analysis/DFSOrder.h"

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/GraphTraits.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/PassManager.h"

#include <cassert>

namespace llvm {
class Function;
class raw_ostream;
} // namespace llvm

namespace compalgo {

/// Dominators of a graph, computed by the Cooper-Harvey-Kennedy algorithm.
///
/// GraphT is the graph type, e.g. `llvm::Function *` for a CFG; GT supplies
/// the entry node and the successors of each node (see DFSOrder.h). The
/// predecessors of a node come from `llvm::GraphTraits<llvm::Inverse<...>>`
/// of the node type, which LLVM provides for basic blocks.
template <class GraphT, class GT = llvm::GraphTraits<GraphT>>
class CHKDominators {
public:
  /// A node of the graph, e.g. `llvm::BasicBlock *` for a CFG.
  using NodeRef = typename GT::NodeRef;

  explicit CHKDominators(const GraphT &G) {
    numberBlocksInRPO(G);
    solveIDoms();
  }

  /// The reachable nodes in reverse postorder; the entry comes first.
  llvm::ArrayRef<NodeRef> nodesInRPO() const { return RPO; }

  /// True if N is reachable from the entry.
  bool isReachable(NodeRef N) const { return RPONumber.contains(N); }

  /// True if A dominates B: A is on the tree path from the entry to B. Walk
  /// up from B while B's number is larger than A's (ancestors have smaller
  /// numbers), and see whether the walk lands on A.
  bool dominates(NodeRef A, NodeRef B) const {
    if (!isReachable(A) || !isReachable(B))
      return false;
    unsigned ANum = RPONumber.lookup(A), Finger = RPONumber.lookup(B);
    while (Finger > ANum)
      Finger = IDomNumber[Finger];
    return Finger == ANum;
  }

  /// The immediate dominator of N; null for the entry and unreachable nodes.
  NodeRef getIDom(NodeRef N) const {
    if (!isReachable(N) || RPONumber.lookup(N) == 0)
      return NodeRef();
    return RPO[IDomNumber[RPONumber.lookup(N)]];
  }

  /// How many passes the iteration made, the last of which changed nothing.
  unsigned getNumPasses() const { return NumPasses; }

private:
  static constexpr unsigned Undefined = ~0U;

  /// Number the reachable nodes 0, 1, 2, ... in reverse postorder.
  void numberBlocksInRPO(const GraphT &G) {
    DFSOrder<GraphT, GT> DFS(G);
    for (NodeRef N : DFS.rpo()) {
      RPONumber[N] = RPO.size();
      RPO.push_back(N);
    }
  }

  /// Section 4: the nearest common ancestor of nodes F1 and F2 (given by
  /// number) in the dominator tree built so far. Always move the finger on
  /// the larger number up: that node cannot be an ancestor of the other.
  unsigned intersect(unsigned F1, unsigned F2) const {
    while (F1 != F2) {
      while (F1 > F2)
        F1 = IDomNumber[F1];
      while (F2 > F1)
        F2 = IDomNumber[F2];
    }
    return F1;
  }

  /// Section 5: iterate idom(N) = intersection of N's processed
  /// predecessors, in reverse postorder, until a pass changes nothing.
  void solveIDoms() {
    IDomNumber.assign(RPO.size(), Undefined);
    if (RPO.empty())
      return;
    IDomNumber[0] = 0; // The entry: marks it as defined.

    bool Changed = true;
    while (Changed) {
      Changed = false;
      ++NumPasses;
      for (unsigned N = 1; N < RPO.size(); ++N) {
        unsigned NewIDom = Undefined;
        for (NodeRef Pred : llvm::children<llvm::Inverse<NodeRef>>(RPO[N])) {
          auto It = RPONumber.find(Pred);
          if (It == RPONumber.end())
            continue; // Unreachable predecessor: skip it.
          unsigned P = It->second;
          if (IDomNumber[P] == Undefined)
            continue; // Not processed yet (a back edge): skip it.
          NewIDom = NewIDom == Undefined ? P : intersect(P, NewIDom);
        }
        assert(NewIDom != Undefined &&
               "the DFS parent is always an already processed predecessor");

        if (IDomNumber[N] != NewIDom) {
          IDomNumber[N] = NewIDom;
          Changed = true;
        }
      }
    }
  }

  llvm::SmallVector<NodeRef, 16> RPO;          // Number -> node.
  llvm::DenseMap<NodeRef, unsigned> RPONumber; // Node -> number.
  llvm::SmallVector<unsigned, 16> IDomNumber;  // Number -> idom's number.
  unsigned NumPasses = 0;
};

/// Analysis pass: dominators of a function's CFG by the Cooper-Harvey-Kennedy
/// algorithm. Other passes get the result with
/// `FAM.getResult<CHKDominatorsAnalysis>(F)`.
class CHKDominatorsAnalysis
    : public llvm::AnalysisInfoMixin<CHKDominatorsAnalysis> {
  friend llvm::AnalysisInfoMixin<CHKDominatorsAnalysis>;
  static llvm::AnalysisKey Key;

public:
  using Result = CHKDominators<llvm::Function *>;
  Result run(llvm::Function &F, llvm::FunctionAnalysisManager &FAM);
};

/// Printer pass for CHKDominatorsAnalysis, run with
/// `opt -passes='print<dom-chk>'`.
class CHKDominatorsPrinterPass
    : public llvm::RequiredPassInfoMixin<CHKDominatorsPrinterPass> {
  llvm::raw_ostream &OS;

public:
  explicit CHKDominatorsPrinterPass(llvm::raw_ostream &OS) : OS(OS) {}
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_FOUNDATIONS_ANALYSIS_DOMINATORSCHK_H
