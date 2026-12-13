//===- DomTree.h - The dominator tree as a data structure -------*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The dominator tree as a data structure: built from the immediate
// dominators, and answering the questions compilers ask it, fast.
//
// This is part 3 of the dominator lessons. Parts 1 and 2
// (DominatorsIterative.h, DominatorsCHK.h) compute the immediate dominator
// idom(N) of every block. This part turns those idoms into the tree that
// the rest of the compiler uses (dominance frontiers, SSA construction,
// GVN, ...). It is named DomTree to keep it apart from llvm::DominatorTree,
// LLVM's own version.
//
// 1. WHAT THE ALGORITHMS GIVE US, AND WHAT WE NEED
// ------------------------------------------------
// Computing dominators gives one idom per block. Since the tree's edges are
// exactly idom(N) -> N, the idoms already *are* the dominator tree, stored
// as parent pointers. No separate tree-building algorithm is needed.
//
// But parent pointers only let us walk *up*. Clients of the tree ask three
// kinds of questions:
//
//   a. "What are N's children?" Walking the tree downward: dominance
//      frontiers and SSA renaming visit the tree top-down or bottom-up.
//   b. "Does A dominate B?" Asked constantly: the SSA rule "a definition
//      dominates its uses", GVN, code motion, the IR verifier.
//   c. "Which block is the nearest common dominator of A and B?" The
//      deepest block that dominates both. Used to place one instruction
//      so that it dominates several uses, e.g. when hoisting common code.
//
// The next three sections answer each of them.
//
// 2. CHILDREN: ONE PASS OVER THE IDOMS
// ------------------------------------
// For every block N except the entry, add N to the child list of idom(N).
// One pass, O(N).
//
// In the same pass, compute each node's *level* (depth in the tree): the
// entry has level 0, and level(N) = level(idom(N)) + 1. Doing the pass in
// reverse postorder guarantees idom(N) is handled before N, because a
// dominator always comes before the blocks it dominates in RPO (see part
// 2), so level(idom(N)) is already known.
//
// 3. "DOES A DOMINATE B?" IN O(1): DFS INTERVALS
// ----------------------------------------------
// A dominates B exactly when A is an ancestor of B in the dominator tree
// (or A == B). Three ways to answer that:
//
//   * Walk up from B to the root, looking for A: no extra memory, but
//     O(depth) per question.
//   * Store every dominator set (part 1): O(1) per question, but O(N^2)
//     memory.
//   * Number the tree by a DFS: O(1) per question, O(N) memory. This is
//     what is used here.
//
// The DFS numbering: walk the *dominator tree* depth first with one counter.
// When the walk enters a node, give it DFSIn = counter++; when it leaves the
// node (all children done), give it DFSOut = counter++. Each node gets an
// interval [DFSIn, DFSOut], and everything in its subtree is numbered
// while the walk is inside it, so the descendants' intervals nest inside
// the node's interval, like parentheses. Hence:
//
//   A dominates B  <=>  DFSIn(A) <= DFSIn(B)  and  DFSOut(B) <= DFSOut(A)
//
// This is the same "parenthesis" property as in EdgeClassification.h,
// applied to the dominator tree instead of the DFS tree of the CFG.
//
// The catch: the numbers are only valid while the CFG does not change. A
// transformation that changes the CFG must update the tree and renumber.
//
// 4. NEAREST COMMON DOMINATOR: WALK UP BY LEVEL
// ---------------------------------------------
// The nearest common dominator of A and B is their lowest common ancestor
// in the dominator tree. With levels it is the classic two-pointer walk:
//
//   while A != B:
//     if level(A) < level(B): swap(A, B)   // make A the deeper one
//     A = idom(A)
//   return A
//
// A deeper node cannot be an ancestor of a shallower one, so moving the
// deeper one up never skips the answer; at equal levels and A != B,
// neither is an ancestor of the other, so moving either is safe. It costs
// O(depth). (CHK's intersect() in part 2 is the same walk, using RPO
// numbers instead of levels to decide which finger to move.)
//
// In the code: buildChildrenAndLevels(), numberByDFS(), dominates() and
// findNearestCommonDominator().
//
// 5. WORKED EXAMPLE
// -----------------
// The CFG of parts 1 and 2, `do { if (p) b(); else c(); } while (q);`:
//
//   entry -> a;  a -> b, c;  b -> d;  c -> d;  d -> a, exit
//
// idoms: a: entry; b, c, d: a; exit: d. Children are listed in RPO
// (entry a c b d exit), and the DFS over the tree numbers them so:
//
//   node    level  [DFSIn, DFSOut]
//   ----    -----  ---------------
//   entry     0    [ 0, 11]
//     a       1    [ 1, 10]
//       c     2    [ 2,  3]
//       b     2    [ 4,  5]
//       d     2    [ 6,  9]
//         exit 3   [ 7,  8]
//
//   dominates(a, exit):   1 <= 7 and 8 <= 10              -> yes
//   dominates(b, exit):   4 <= 7, but 8 <= 5 is false     -> no
//   nearest common dominator of c and exit:
//     exit (level 3) is deeper than c (2):          move exit up to d
//     d and c are at the same level, d != c:        move d up to a
//     c (2) is deeper than a (1):                   move c up to a
//     both on a                                           -> a
//
// 6. WHAT LLVM's DominatorTree ADDS
// ---------------------------------
// llvm::DominatorTree stores the same things in DomTreeNode objects (idom,
// children, level, DFS numbers). It does not number the tree up front:
// dominates() first walks up the tree, and only after more than 32 such
// slow queries does it compute the DFS numbers and switch to the O(1)
// check. It also updates the tree incrementally when transformations
// change the CFG (DomTreeUpdater), instead of recomputing it; that is an
// advanced topic, rarely asked in interviews, and not covered here.
//
// 7. INTERVIEW NOTES
// ------------------
// Key facts:
//   * The idoms are the dominator tree (as parent pointers); the root is
//     the entry; Dom(N) is the path from the root to N.
//   * The dominator tree is not a subgraph of the CFG: idom(N) -> N need
//     not be a CFG edge (in an if/else, join's idom is the entry).
//   * A dominator of N is an ancestor of N in every DFS tree of the CFG,
//     but not every DFS ancestor of N dominates N (an if/else's then block
//     is a DFS ancestor of join).
//   * DFS intervals give O(1) dominates() after O(N) numbering; levels give
//     the nearest common dominator in O(depth).
//
// Questions you may be asked:
//   * "How do you build the dominator tree from the idoms?" Section 2.
//   * "How do you answer dominates(A, B) quickly? What are the
//     trade-offs?" Section 3: walk up (O(depth), no memory), sets (O(1),
//     O(N^2) memory), DFS intervals (O(1), O(N) memory, but invalid once
//     the CFG changes).
//   * "Find the lowest common ancestor of two nodes in a tree." Section 4,
//     the level-based walk; it is exactly the nearest common dominator.
//   * "Where is the nearest common dominator used?" To find a single place
//     for an instruction that must dominate several uses: hoisting common
//     code, inserting a shared computation.
//
// Common mistakes:
//   * Using the DFS numbers after the CFG changed.
//   * Mixing up strict and non-strict comparisons (A dominates A, but does
//     not strictly dominate it).
//   * In the nearest common dominator walk, moving the shallower node: it
//     can step past the answer and walk off the top of the tree.
//   * Thinking "A comes before B in RPO" means "A dominates B". It does
//     not: in an if/else, then comes before join in RPO but does not
//     dominate it.
//
// REFERENCES
// ----------
//   * Cooper, Torczon. "Engineering a Compiler", section on dominance (the
//     dominator tree).
//   * LLVM: llvm/include/llvm/Support/GenericDomTree.h, the DomTreeNode and
//     DominatorTreeBase classes.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_FOUNDATIONS_ANALYSIS_DOMTREE_H
#define COMPALGO_FOUNDATIONS_ANALYSIS_DOMTREE_H

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/PassManager.h"

#include <cassert>
#include <utility> // std::swap

namespace llvm {
class BasicBlock;
class Function;
class raw_ostream;
} // namespace llvm

namespace compalgo {

/// The dominator tree of a graph, built from immediate dominators.
///
/// NodeRef is the node type, e.g. `llvm::BasicBlock *`. The tree is built
/// from any dominator result that offers nodesInRPO() and getIDom(), i.e.
/// from IterativeDominators (part 1) or CHKDominators (part 2).
template <class NodeRef> class DomTree {
public:
  template <class DomInfoT> explicit DomTree(const DomInfoT &Dom) {
    buildChildrenAndLevels(Dom);
    numberByDFS();
  }

  /// The root of the tree: the entry node.
  NodeRef getRoot() const { return Nodes.front().Node; }

  /// True if N is in the tree, i.e. reachable from the entry.
  bool contains(NodeRef N) const { return Index.contains(N); }

  /// The tree nodes in reverse postorder of the graph; the root comes
  /// first, and every node comes after its idom.
  llvm::ArrayRef<NodeRef> nodesInRPO() const { return RPO; }

  /// N's parent in the tree; null for the root.
  NodeRef getIDom(NodeRef N) const { return get(N).IDom; }

  /// The nodes whose idom is N, in reverse postorder.
  llvm::ArrayRef<NodeRef> children(NodeRef N) const { return get(N).Children; }

  /// Depth in the tree: 0 for the root.
  unsigned getLevel(NodeRef N) const { return get(N).Level; }

  /// The DFS interval of N (section 3).
  unsigned getDFSIn(NodeRef N) const { return get(N).DFSIn; }
  unsigned getDFSOut(NodeRef N) const { return get(N).DFSOut; }

  /// True if A dominates B, in O(1) by DFS intervals (section 3). Nodes not
  /// in the tree neither dominate nor are dominated.
  bool dominates(NodeRef A, NodeRef B) const {
    if (!contains(A) || !contains(B))
      return false;
    return get(A).DFSIn <= get(B).DFSIn && get(B).DFSOut <= get(A).DFSOut;
  }

  /// True if A dominates B and A != B.
  bool properlyDominates(NodeRef A, NodeRef B) const {
    return A != B && dominates(A, B);
  }

  /// The deepest node that dominates both A and B (section 4).
  NodeRef findNearestCommonDominator(NodeRef A, NodeRef B) const {
    assert(contains(A) && contains(B) && "nodes must be in the tree");
    while (A != B) {
      if (getLevel(A) < getLevel(B))
        std::swap(A, B); // Make A the deeper one.
      A = getIDom(A);
    }
    return A;
  }

private:
  struct TreeNode {
    NodeRef Node;
    NodeRef IDom; // Null for the root.
    llvm::SmallVector<NodeRef, 4> Children;
    unsigned Level = 0;
    unsigned DFSIn = 0;
    unsigned DFSOut = 0;
  };

  const TreeNode &get(NodeRef N) const {
    assert(contains(N) && "node is not in the tree");
    return Nodes[Index.lookup(N)];
  }

  /// Section 2: one pass over the nodes in RPO. Each node's idom comes
  /// earlier, so the idom's level is already known.
  template <class DomInfoT> void buildChildrenAndLevels(const DomInfoT &Dom) {
    for (NodeRef N : Dom.nodesInRPO()) {
      Index[N] = Nodes.size();
      RPO.push_back(N);
      TreeNode T;
      T.Node = N;
      T.IDom = Dom.getIDom(N);
      Nodes.push_back(std::move(T));
    }
    for (TreeNode &T : llvm::drop_begin(Nodes)) {
      TreeNode &Parent = Nodes[Index.lookup(T.IDom)];
      Parent.Children.push_back(T.Node);
      T.Level = Parent.Level + 1;
    }
  }

  /// Section 3: walk the tree depth first with one counter, giving each
  /// node DFSIn when the walk enters it and DFSOut when it leaves. The
  /// walk uses an explicit stack, like the DFS in DFSOrder.h; a tree needs
  /// no "visited" set, since every node has exactly one parent.
  void numberByDFS() {
    if (Nodes.empty())
      return;
    unsigned Counter = 0;

    /// The walk is inside node Nodes[NodeIndex], and its first NextChild
    /// children are done.
    struct StackFrame {
      unsigned NodeIndex;
      unsigned NextChild;
    };
    llvm::SmallVector<StackFrame, 16> Stack;

    auto Enter = [&](unsigned I) {
      Nodes[I].DFSIn = Counter++;
      Stack.push_back({I, 0});
    };
    auto Leave = [&]() {
      Nodes[Stack.back().NodeIndex].DFSOut = Counter++;
      Stack.pop_back();
    };

    Enter(0); // The root.
    while (!Stack.empty()) {
      StackFrame &Top = Stack.back();
      const TreeNode &T = Nodes[Top.NodeIndex];
      if (Top.NextChild == T.Children.size()) {
        Leave();
        continue;
      }
      // Advance before Enter, which may move Stack's elements and so
      // invalidate `Top` (as in DFSOrder.h).
      NodeRef Child = T.Children[Top.NextChild];
      ++Top.NextChild;
      Enter(Index.lookup(Child));
    }
  }

  llvm::SmallVector<TreeNode, 16> Nodes;   // In RPO; Nodes[0] is the root.
  llvm::SmallVector<NodeRef, 16> RPO;      // Nodes[i].Node, for nodesInRPO().
  llvm::DenseMap<NodeRef, unsigned> Index; // Node -> position in Nodes.
};

/// Analysis pass: the dominator tree of a function's CFG, built from the
/// idoms of CHKDominatorsAnalysis (part 2). Other passes get it with
/// `FAM.getResult<DomTreeAnalysis>(F)`.
class DomTreeAnalysis : public llvm::AnalysisInfoMixin<DomTreeAnalysis> {
  friend llvm::AnalysisInfoMixin<DomTreeAnalysis>;
  static llvm::AnalysisKey Key;

public:
  using Result = DomTree<llvm::BasicBlock *>;
  Result run(llvm::Function &F, llvm::FunctionAnalysisManager &FAM);
};

/// Printer pass for DomTreeAnalysis, run with `opt -passes='print<dom-tree>'`.
class DomTreePrinterPass
    : public llvm::RequiredPassInfoMixin<DomTreePrinterPass> {
  llvm::raw_ostream &OS;

public:
  explicit DomTreePrinterPass(llvm::raw_ostream &OS) : OS(OS) {}
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_FOUNDATIONS_ANALYSIS_DOMTREE_H
