//===- DominanceFrontierCytron.h - Dominance frontiers (Cytron) -*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Dominance frontiers, defined from first principles and computed with the
// algorithm of Cytron, Ferrante, Rosen, Wegman and Zadeck: a bottom-up walk
// of the dominator tree.
//
// This is part 1 of 2. Part 2, DominanceFrontierCHK.h, computes the same
// frontiers with the Cooper-Harvey-Kennedy algorithm. Both build on the
// dominator lessons, especially DomTree.h.
//
// 1. WHAT IS THE DOMINANCE FRONTIER?
// ----------------------------------
// Block X dominates a region of the CFG: the blocks in its dominator
// subtree. The *dominance frontier* of X, DF(X), is where that region ends:
// the blocks just outside it, which control flow can reach straight from
// inside it.
//
// Definition: Y is in DF(X) when
//
//   a. X dominates some predecessor P of Y, and
//   b. X does not strictly dominate Y.
//
// Read it as: "you can get to Y from a block X controls (a), but you can
// also get to Y without going through X (b)". So Y is the first place where
// X's control "fades out".
//
// Example, an if/else:
//
//            entry
//            /   \
//         then   else       DF(then) = {join}: then dominates itself, a
//            \   /          predecessor of join, but does not dominate
//            join           join (the path through else avoids then).
//                           DF(else) = {join}, for the same reason.
//                           DF(entry) = DF(join) = {}.
//
// Note that X itself can be in DF(X): in a loop, the header dominates the
// latch, a predecessor of the header, but does not *strictly* dominate
// itself. So the header is in its own frontier.
//
// 2. WHY COMPILERS NEED IT: WHERE PHI NODES GO
// -------------------------------------------
// In SSA form every variable is assigned exactly once, and where control
// flow paths with different assignments meet, a phi node picks the right
// value. Suppose x is assigned in block X. Every block X dominates sees
// that assignment (or a later one); no merging is needed there. The first
// blocks where paths with and without X's assignment can meet are exactly
// the blocks in DF(X). So DF(X) is where X's assignment needs phi nodes.
//
// In the if/else: if x is assigned in then, the phi for x goes in join, and
// DF(then) = {join}.
//
// (A phi node is itself a new assignment, so its own frontier may need phis
// too. Repeating that gives the *iterated* dominance frontier, DF+, which
// is part of the SSA construction lesson.)
//
// Also: the dominance frontier of the *reversed* CFG (the post-dominance
// frontier) gives control dependence, which program slicing and some
// optimizations use.
//
// 3. FIRST PRINCIPLES: COMPUTING DF FROM THE DEFINITION
// -----------------------------------------------------
// The definition can be checked directly: for every pair of blocks (X, Y),
// test conditions a and b with the dominator tree. That costs O(N^2) pairs
// times the predecessor checks: too slow for a compiler, but the right way
// to compute a small DF *by hand*:
//
//   for each block X:
//     look at every block X dominates (X's dominator subtree);
//     collect their successors;
//     drop the ones X strictly dominates.  What is left is DF(X).
//
// This repository uses exactly that check, in builds with assertions
// enabled, to verify both algorithms.
//
// 4. CYTRON'S IDEA: SPLIT DF(X) INTO TWO PARTS
// --------------------------------------------
// Take a Y in DF(X), with P the predecessor of Y that X dominates
// (condition a). Either P is X itself, or P is strictly below X in the
// dominator tree, i.e. inside the subtree of one of X's children Z. That
// splits DF(X) in two:
//
//   DF_local(X): Y is a CFG successor of X, and X does not strictly
//       dominate Y.
//   DF_up(X): Y is in DF(Z) for a child Z of X in the dominator tree, and
//       X does not strictly dominate Y. (Z dominates P, so Y passes
//       condition a for Z; whatever escapes Z's region and also escapes X's
//       is in X's frontier.)
//
//   DF(X) = DF_local(X)  U  DF_up(X)
//
// DF_up(X) needs the frontiers of X's children, so the children must be
// done first: visit the dominator tree bottom-up.
//
// The cheap test. In both parts, "X does not strictly dominate Y" can be
// replaced by "idom(Y) != X". One direction is obvious: idom(Y) == X means
// X strictly dominates Y. For the other, suppose X strictly dominates Y and
// let W = idom(Y). One observation does the work: if P is a predecessor of
// Y and W != Y dominates Y, then W dominates P (any path to P, followed by
// the edge P -> Y, is a path to Y, so it passes W, and before reaching Y).
//
//   * DF_local: Y is a successor of X, so W dominates X. X dominates Y, so
//     X dominates W too (W is Y's closest dominator). Hence W == X.
//   * DF_up: Y is in DF(Z) and Z dominates a predecessor P of Y, and so
//     does W. Two dominators of the same block lie on one tree path, so W
//     and Z are ancestor and descendant. If W were Z or below it, Z would
//     strictly dominate Y, which Y in DF(Z) rules out. So W is above Z,
//     and below or at X; as Z is X's child, W == X.
//
// So both parts become one-line checks:
//
//   for each X, children before parents:
//     DF_local: for each CFG successor Y of X:
//                 if idom(Y) != X: add Y to DF(X)
//     DF_up:    for each child Z of X, for each Y in DF(Z):
//                 if idom(Y) != X: add Y to DF(X)
//
// The bottom-up order is easy to get: in reverse postorder every block
// comes after its idom (DomTree.h), so *reversed* RPO puts every block
// before its idom, i.e. children before parents.
//
// In the code: addDFLocal() and addDFUp().
//
// 5. WORKED EXAMPLE
// -----------------
// The CFG of the dominator lessons, `do { if (p) b(); else c(); } while (q);`
//
//   entry -> a;  a -> b, c;  b -> d;  c -> d;  d -> a, exit
//
//   idoms: a: entry; b, c, d: a; exit: d.  RPO: entry a c b d exit.
//
// Bottom-up (reversed RPO): exit d b c a entry.
//
//   exit:  no successors, no children.               DF(exit)  = {}
//   d:     local: a (idom(a) = entry != d)  -> a
//                 exit (idom(exit) = d)      -> no
//          up:    child exit has DF {}.             DF(d)     = {a}
//   b:     local: d (idom(d) = a != b)      -> d      DF(b)     = {d}
//   c:     local: d (idom(d) = a != c)      -> d      DF(c)     = {d}
//   a:     local: b, c (idom = a)           -> no
//          up:    child c: d (idom(d) = a)  -> no
//                 child b: d                -> no
//                 child d: a (idom(a) = entry != a) -> a
//                                                    DF(a)     = {a}
//   entry: local: a (idom(a) = entry)       -> no
//          up:    child a: a (idom(a) = entry) -> no
//                                                    DF(entry) = {}
//
// Reading it as phi placement: a variable assigned in b or c needs a phi in
// d (the if/else join); one assigned in d needs a phi in a (the loop
// header, which receives the value around the back edge).
//
// 6. INTERVIEW NOTES
// ------------------
// Key facts:
//   * Y is in DF(X): X dominates a predecessor of Y but does not strictly
//     dominate Y. The frontier is where X's dominance ends.
//   * Phis for a variable assigned in X go in DF(X) (and, iterated, DF+).
//   * Only join points (blocks with two or more predecessors) can be in any
//     frontier: a block with one predecessor is dominated by it.
//   * A loop header is in its own frontier; the entry's frontier is empty.
//   * The post-dominance frontier gives control dependence.
//   * Cytron: DF(X) = DF_local(X) U DF_up(X), dominator tree bottom-up.
//     Total time O(N + E + sum of all |DF(X)|); quadratic only in rare
//     worst cases.
//
// Questions you may be asked:
//   * "Compute the dominance frontiers of this CFG." Find the idoms first,
//     then use section 3 (by definition) or the walk of part 2, which is
//     the quickest by hand.
//   * "Why do phis go on the dominance frontier?" Section 2.
//   * "Derive Cytron's algorithm / why is idom(Y) != X the right test?"
//     Section 4.
//   * "Is X ever in DF(X)?" Yes, for loop headers (section 1).
//
// Common mistakes:
//   * Using "X does not dominate Y" instead of "does not *strictly*
//     dominate": that wrongly drops the loop header from its own frontier.
//   * Processing a parent before its children (DF_up needs the children's
//     frontiers).
//   * Confusing DF(X) with the successors of X.
//
// REFERENCES
// ----------
//   * R. Cytron, J. Ferrante, B. K. Rosen, M. N. Wegman, F. K. Zadeck.
//     "Efficiently Computing Static Single Assignment Form and the Control
//     Dependence Graph". ACM TOPLAS 13(4), 1991.
//   * Cooper, Torczon. "Engineering a Compiler", chapter on SSA form
//     (dominance frontiers).
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_FOUNDATIONS_ANALYSIS_DOMINANCEFRONTIERCYTRON_H
#define COMPALGO_FOUNDATIONS_ANALYSIS_DOMINANCEFRONTIERCYTRON_H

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

/// Dominance frontiers of a graph, computed by Cytron's bottom-up walk of
/// the dominator tree.
///
/// GraphT is the graph type, e.g. `llvm::Function *` for a CFG; GT supplies
/// the successors of each node (see DFSOrder.h).
template <class GraphT, class GT = llvm::GraphTraits<GraphT>>
class CytronDominanceFrontier {
public:
  /// A node of the graph, e.g. `llvm::BasicBlock *` for a CFG.
  using NodeRef = typename GT::NodeRef;

  explicit CytronDominanceFrontier(const DomTree<NodeRef> &DT) {
    // Children before parents: reversed RPO (section 4).
    for (NodeRef X : llvm::reverse(DT.nodesInRPO())) {
      addDFLocal(X, DT);
      addDFUp(X, DT);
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
  /// Add Y to DF(X), unless it is already there. (Two edges from X to Y, or
  /// Y coming up from two children, would otherwise add it twice.)
  void addToFrontier(NodeRef X, NodeRef Y) {
    llvm::SmallVector<NodeRef, 4> &Set = DF[X];
    if (!llvm::is_contained(Set, Y))
      Set.push_back(Y);
  }

  /// DF_local(X): the CFG successors Y of X with idom(Y) != X.
  void addDFLocal(NodeRef X, const DomTree<NodeRef> &DT) {
    for (NodeRef Y : llvm::make_range(GT::child_begin(X), GT::child_end(X)))
      if (DT.getIDom(Y) != X)
        addToFrontier(X, Y);
  }

  /// DF_up(X): the Y in DF(Z), for each child Z of X in the dominator tree,
  /// with idom(Y) != X. The children were done before X (bottom-up).
  void addDFUp(NodeRef X, const DomTree<NodeRef> &DT) {
    for (NodeRef Z : DT.children(X)) {
      // Copy DF(Z): adding to DF(X) may grow the map and move DF(Z).
      llvm::SmallVector<NodeRef, 4> ChildFrontier(frontier(Z));
      for (NodeRef Y : ChildFrontier)
        if (DT.getIDom(Y) != X)
          addToFrontier(X, Y);
    }
  }

  llvm::DenseMap<NodeRef, llvm::SmallVector<NodeRef, 4>> DF;
};

/// Analysis pass: dominance frontiers of a function's CFG by Cytron's
/// algorithm, using our DomTreeAnalysis. Other passes get the result with
/// `FAM.getResult<CytronDominanceFrontierAnalysis>(F)`.
class CytronDominanceFrontierAnalysis
    : public llvm::AnalysisInfoMixin<CytronDominanceFrontierAnalysis> {
  friend llvm::AnalysisInfoMixin<CytronDominanceFrontierAnalysis>;
  static llvm::AnalysisKey Key;

public:
  using Result = CytronDominanceFrontier<llvm::Function *>;
  Result run(llvm::Function &F, llvm::FunctionAnalysisManager &FAM);
};

/// Printer pass for CytronDominanceFrontierAnalysis, run with
/// `opt -passes='print<df-cytron>'`.
class CytronDominanceFrontierPrinterPass
    : public llvm::RequiredPassInfoMixin<CytronDominanceFrontierPrinterPass> {
  llvm::raw_ostream &OS;

public:
  explicit CytronDominanceFrontierPrinterPass(llvm::raw_ostream &OS) : OS(OS) {}
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_FOUNDATIONS_ANALYSIS_DOMINANCEFRONTIERCYTRON_H
