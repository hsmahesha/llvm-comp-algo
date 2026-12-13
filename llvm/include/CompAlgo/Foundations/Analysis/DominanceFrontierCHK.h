//===- DominanceFrontierCHK.h - Dominance frontiers (CHK) -------*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Dominance frontiers with the Cooper-Harvey-Kennedy (CHK) algorithm, from
// "A Simple, Fast Dominance Algorithm" (the same paper as DominatorsCHK.h).
//
// This is part 2 of 2. Part 1, DominanceFrontierCytron.h, defines the
// dominance frontier, explains why phi nodes go there, and computes it with
// Cytron's algorithm. Read it first; this file only explains what changes.
//
// 1. TURNING THE QUESTION AROUND
// ------------------------------
// Cytron asks, for each block X: "which blocks are in DF(X)?". CHK asks the
// opposite, for each block B: "whose frontiers is B in?". Recall the
// definition: B is in DF(X) when X dominates a predecessor P of B but does
// not strictly dominate B.
//
// 2. ONLY JOIN POINTS MATTER
// --------------------------
// If B has a single predecessor P, every path to B goes through P, so P
// dominates B and in fact P == idom(B). Any X that dominates P then
// strictly dominates B too, so B is in nobody's frontier. Only *join
// points*, blocks with two or more predecessors, can be in a frontier.
//
// 3. WALK UP FROM EACH PREDECESSOR TO idom(B)
// -------------------------------------------
// Take a join point B and one predecessor P. Which X dominate P but do not
// strictly dominate B?
//
//   * The X that dominate P are exactly P and its ancestors in the
//     dominator tree: the path P, idom(P), idom(idom(P)), ... up to the
//     entry.
//   * idom(B) dominates P (see the observation in part 1, section 4), so
//     idom(B) is on that path. idom(B) and everything above it strictly
//     dominate B: those are out.
//   * The blocks on the path strictly below idom(B) do not dominate B: B's
//     dominators are idom(B) and its ancestors (and B itself, but B being
//     on this part of the path just means B is in its own frontier, which
//     is correct; see part 1, section 1).
//
// So: start a "runner" at P and walk up the dominator tree, adding B to the
// frontier of every block the runner visits, until it reaches idom(B).
//
//   for each join point B:
//     for each predecessor P of B:
//       Runner = P
//       while Runner != idom(B):
//         add B to DF(Runner)
//         Runner = idom(Runner)
//
// The ">= 2 predecessors" test only saves time: with one predecessor, P
// is idom(B) and the walk stops at once.
//
// In the code: isJoinPoint() and runUpFrom().
//
// 4. WORKED EXAMPLE
// -----------------
// The CFG of part 1, `do { if (p) b(); else c(); } while (q);`
//
//   entry -> a;  a -> b, c;  b -> d;  c -> d;  d -> a, exit
//
//   idoms: a: entry; b, c, d: a; exit: d.
//   Join points: a (preds entry, d) and d (preds b, c).
//
//   B = a, idom(a) = entry:
//     from entry: already at idom(a), nothing to add.
//     from d:     d != entry: add a to DF(d); up to a.
//                 a != entry: add a to DF(a); up to entry. Stop.
//   B = d, idom(d) = a:
//     from b:     b != a: add d to DF(b); up to a. Stop.
//     from c:     c != a: add d to DF(c); up to a. Stop.
//
//   DF(a) = {a}, DF(b) = {d}, DF(c) = {d}, DF(d) = {a}, all others {}:
//   the same as Cytron's result in part 1.
//
// 5. INTERVIEW NOTES
// ------------------
// Key facts:
//   * CHK: for each join point B and each predecessor P, walk up the
//     dominator tree from P to idom(B), adding B to the frontier of every
//     block passed (P included, idom(B) excluded).
//   * It needs only the idoms (no child lists, no bottom-up order), so it
//     is a few lines on top of any dominator algorithm.
//   * Time: proportional to the total size of all frontiers plus the
//     number of edges, like Cytron's.
//
// Questions you may be asked:
//   * "Compute the dominance frontiers of this CFG by hand." This walk is
//     the quickest way: find the join points, and walk up from each
//     predecessor to the join point's idom.
//   * "Why only join points?" Section 2.
//   * "Why stop at idom(B)?" idom(B) and its ancestors strictly dominate B;
//     the blocks below it on the path do not (section 3).
//   * "Cytron or CHK?" Same result and similar cost; CHK is simpler to
//     write, Cytron's derivation explains the structure of DF better.
//
// Common mistakes:
//   * Adding B to DF(idom(B)) too (walking one step too far).
//   * Skipping the predecessor itself (the runner starts *at* P).
//   * Counting unreachable predecessors.
//
// REFERENCES
// ----------
//   * K. D. Cooper, T. J. Harvey, K. Kennedy. "A Simple, Fast Dominance
//     Algorithm". Software Practice and Experience, 2001 (section on
//     dominance frontiers).
//   * Cooper, Torczon. "Engineering a Compiler", chapter on SSA form.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_FOUNDATIONS_ANALYSIS_DOMINANCEFRONTIERCHK_H
#define COMPALGO_FOUNDATIONS_ANALYSIS_DOMINANCEFRONTIERCHK_H

#include "CompAlgo/Foundations/Analysis/DomTree.h"

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/GraphTraits.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/PassManager.h"

namespace llvm {
class Function;
class raw_ostream;
} // namespace llvm

namespace compalgo {

/// Dominance frontiers of a graph, computed by the Cooper-Harvey-Kennedy
/// walk from the predecessors of each join point.
///
/// GraphT is the graph type, e.g. `llvm::Function *` for a CFG. The
/// predecessors of a node come from `llvm::GraphTraits<llvm::Inverse<...>>`
/// of the node type, which LLVM provides for basic blocks.
template <class GraphT, class GT = llvm::GraphTraits<GraphT>>
class CHKDominanceFrontier {
public:
  /// A node of the graph, e.g. `llvm::BasicBlock *` for a CFG.
  using NodeRef = typename GT::NodeRef;

  explicit CHKDominanceFrontier(const DomTree<NodeRef> &DT) {
    for (NodeRef B : DT.nodesInRPO()) {
      llvm::SmallVector<NodeRef, 4> Preds = reachablePreds(B, DT);
      if (!isJoinPoint(Preds))
        continue;
      for (NodeRef P : Preds)
        runUpFrom(P, B, DT);
    }
  }

  /// DF(X), in no particular order. Empty for unreachable nodes.
  llvm::ArrayRef<NodeRef> frontier(NodeRef X) const {
    auto It = DF.find(X);
    if (It == DF.end())
      return {};
    return It->second;
  }

private:
  /// B's predecessors that are reachable from the entry. Unreachable ones
  /// are not in the dominator tree and say nothing about dominance.
  static llvm::SmallVector<NodeRef, 4>
  reachablePreds(NodeRef B, const DomTree<NodeRef> &DT) {
    llvm::SmallVector<NodeRef, 4> Preds;
    for (NodeRef P : llvm::children<llvm::Inverse<NodeRef>>(B))
      if (DT.contains(P))
        Preds.push_back(P);
    return Preds;
  }

  /// Section 2: only blocks with two or more predecessors can be in a
  /// frontier.
  static bool isJoinPoint(llvm::ArrayRef<NodeRef> Preds) {
    return Preds.size() >= 2;
  }

  /// Section 3: walk up the dominator tree from predecessor P of join point
  /// B, adding B to the frontier of every block passed, until idom(B).
  void runUpFrom(NodeRef P, NodeRef B, const DomTree<NodeRef> &DT) {
    for (NodeRef Runner = P; Runner != DT.getIDom(B);
         Runner = DT.getIDom(Runner))
      addToFrontier(Runner, B);
  }

  /// Add B to DF(X), unless it is already there (two predecessors of B can
  /// share an ancestor, and duplicate CFG edges repeat a predecessor).
  void addToFrontier(NodeRef X, NodeRef B) {
    llvm::SmallVector<NodeRef, 4> &Set = DF[X];
    if (!llvm::is_contained(Set, B))
      Set.push_back(B);
  }

  llvm::DenseMap<NodeRef, llvm::SmallVector<NodeRef, 4>> DF;
};

/// Analysis pass: dominance frontiers of a function's CFG by the
/// Cooper-Harvey-Kennedy algorithm, using our DomTreeAnalysis. Other passes
/// get the result with `FAM.getResult<CHKDominanceFrontierAnalysis>(F)`.
class CHKDominanceFrontierAnalysis
    : public llvm::AnalysisInfoMixin<CHKDominanceFrontierAnalysis> {
  friend llvm::AnalysisInfoMixin<CHKDominanceFrontierAnalysis>;
  static llvm::AnalysisKey Key;

public:
  using Result = CHKDominanceFrontier<llvm::Function *>;
  Result run(llvm::Function &F, llvm::FunctionAnalysisManager &FAM);
};

/// Printer pass for CHKDominanceFrontierAnalysis, run with
/// `opt -passes='print<df-chk>'`.
class CHKDominanceFrontierPrinterPass
    : public llvm::RequiredPassInfoMixin<CHKDominanceFrontierPrinterPass> {
  llvm::raw_ostream &OS;

public:
  explicit CHKDominanceFrontierPrinterPass(llvm::raw_ostream &OS) : OS(OS) {}
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_FOUNDATIONS_ANALYSIS_DOMINANCEFRONTIERCHK_H
