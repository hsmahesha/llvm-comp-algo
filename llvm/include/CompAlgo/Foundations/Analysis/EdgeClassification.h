//===- EdgeClassification.h - DFS edge classification -----------*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Classifying the edges of a graph as tree, back, forward or cross edges, by
// a depth-first search (DFS).
//
// THE PROBLEM
// -----------
// A depth-first search (see DFSOrder.h) walks a graph from its entry node.
// Every edge it walks *into a new node* becomes part of a tree, the "DFS
// tree", that connects all reachable nodes to the entry. Every other edge
// leads to a node DFS has already seen. Edge classification answers, for
// each edge, "how does this edge sit relative to the DFS tree?" The answer
// tells us whether the edge closes a cycle, which is how compilers find
// loops.
//
// THE FOUR KINDS OF EDGES
// -----------------------
// Picture the DFS tree drawn with the entry at the top and, under each node,
// its children from left to right in the order DFS discovered them. For an
// edge From -> To:
//
//   tree    - DFS discovered To by walking this edge. To is a child of From.
//             These edges form the DFS tree itself.
//   back    - To is an ancestor of From (or From itself: a self-loop). The
//             edge goes UP the tree, so it closes a cycle: From was reached
//             from To, and now leads back to it.
//   forward - To is a descendant of From, but not its child. The edge goes
//             DOWN the tree, skipping levels: a shortcut to a node already
//             reached through another path from From.
//   cross   - To is neither an ancestor nor a descendant of From. The edge
//             goes SIDEWAYS, always from right to left: into a part of the
//             tree that DFS had already finished before it got to From.
//
// Only back edges close cycles: a graph has a cycle if and only if DFS finds
// a back edge.
//
// WHERE COMPILERS USE THIS
// ------------------------
//   * Loops. Every loop in a program has an edge that jumps from the bottom
//     of the loop back to its top (the "latch" to the "header"); DFS sees
//     it as a back edge. Finding back edges is the first step of finding
//     loops. LLVM's FindFunctionBackedges() does exactly this, and LoopInfo
//     identifies loop headers from the back edges that point to them.
//   * Why RPO works (see DFSOrder.h). For a tree, forward or cross edge
//     From -> To, DFS always finishes To before From, so To comes *after*
//     From in reverse postorder. Only back edges point the other way. That
//     is why, in RPO, a block comes after all its predecessors "except for
//     loops": the exceptions are exactly the back edges. If there are no
//     back edges, RPO is a topological order of the graph.
//   * Reducibility. In a well-structured ("reducible") CFG, such as one
//     built from if/else and while loops, the target of every back edge
//     dominates its source: the only way into a loop is through its
//     header. Checking this needs dominators, our next topic.
//   * The DFS tree itself (the tree edges) is the backbone of further
//     algorithms, such as the Lengauer-Tarjan dominator algorithm and
//     Tarjan's strongly connected components algorithm.
//
// THE BASIC IDEA
// --------------
// DFS already knows enough to classify an edge at the moment it looks at
// it. Each node is in one of three states:
//
//   Unvisited - DFS has not reached it yet.
//   Active    - discovered but not finished: it is on the current DFS path,
//               i.e. it is an ancestor of the node being explored (or that
//               node itself).
//   Finished  - discovered, and all its successors explored.
//
// (Textbooks often call these white, gray and black.) DFS also numbers the
// nodes in the order it discovers them (their preorder number). When DFS
// looks at an edge From -> To (From is always Active at that point), To's
// state decides the kind:
//
//   To is Unvisited  ->  tree     DFS goes on to discover To via this edge.
//   To is Active     ->  back     To is on the path from the entry to From:
//                                 an ancestor of From.
//   To is Finished, and was discovered after From  ->  forward
//                                 To was discovered while From was active,
//                                 so To is in From's subtree: a descendant.
//   To is Finished, and was discovered before From ->  cross
//                                 To is not an ancestor (it is not Active)
//                                 and not a descendant (it was discovered
//                                 before From): it is in an earlier subtree.
//
// The DFS itself is the same as in DFSOrder.h, with three helpers that
// match the words above:
//
//   Discover(N)        - N becomes Active and gets its preorder number.
//   Finish()           - the top frame's node becomes Finished.
//   Classify(From, To) - the kind of edge From -> To, from the table above.
//
// WORKED EXAMPLE
// --------------
// A loop guarded by an if, as in
// `if (p) { do { if (q) b(); } while (r); } else d();`:
//
//   block    successors, in terminator order
//   -----    -----------------------------------
//   entry -> a, d        (if p)
//   a     -> b, c        (loop header: if q)
//   b     -> c
//   c     -> a, exit     (loop latch: while r)
//   d     -> exit
//   exit                 (return)
//
//   step  DFS looks at / does   To's state     result
//   ----  --------------------  -------------  -------------------------
//    1    discover entry [0]
//    2    entry -> a            Unvisited      tree; discover a [1]
//    3    a -> b                Unvisited      tree; discover b [2]
//    4    b -> c                Unvisited      tree; discover c [3]
//    5    c -> a                Active         back
//    6    c -> exit             Unvisited      tree; discover exit [4]
//    7    finish exit, c, b     (no successors left)
//    8    a -> c                Finished, 3>1  forward
//    9    finish a
//   10    entry -> d            Unvisited      tree; discover d [5]
//   11    d -> exit             Finished, 4<5  cross
//   12    finish d, entry
//
// [n] is the preorder number. The tree edges give this DFS tree:
//
//            entry [0]
//            /       \
//        a [1]        d [5]
//          |
//        b [2]
//          |
//        c [3]
//          |
//       exit [4]
//
// and the other three edges sit against it like this:
//
//   c -> a     back     UP the tree, from c to its ancestor a: the loop's
//                       latch jumping back to its header.
//   a -> c     forward  DOWN the tree, skipping b: the path taken when
//                       "if (q)" is false.
//   d -> exit  cross    SIDEWAYS, right to left: from d into a's subtree,
//                       which DFS had already finished.
//
// THINGS TO NOTICE
// ----------------
//   * The kinds depend on the order DFS explores successors. Swap a's
//     successors to (c, b) and a -> c becomes a tree edge while b -> c
//     becomes a cross edge. For reducible CFGs the *back* edges are the
//     same for every order; for irreducible CFGs (a cycle with two entry
//     points) even which edge is "back" depends on the order. The tests
//     show both cases.
//   * A CFG can have two edges between the same pair of blocks, e.g. a
//     switch with two cases jumping to the same block. Each edge is
//     classified separately. If the first one discovers the block (a tree
//     edge), the second is a forward edge: by then its target is a
//     finished child.
//   * Edges out of blocks that are unreachable from the entry are never
//     looked at by DFS, so they get no classification.
//
// INTERVIEW NOTES
// ---------------
// Key facts:
//   * Four kinds: tree (DFS goes to a new node), back (to an ancestor or
//     itself), forward (to a non-child descendant), cross (to a node in an
//     already finished subtree, always one with a smaller preorder number).
//   * A directed graph has a cycle if and only if DFS finds a back edge.
//   * The tree edges form a spanning tree of the reachable nodes, so there
//     are exactly (reachable nodes - 1) of them.
//   * In RPO, only back edges point backward (see WHERE COMPILERS USE THIS).
//   * The kinds can also be read off afterwards from preorder (pre) and
//     postorder (post) numbers. U is an ancestor of V exactly when
//     pre(U) <= pre(V) and post(V) <= post(U): V's discover..finish
//     interval nests inside U's (the "parenthesis" property). For a
//     non-tree edge U -> V: back if V is an ancestor of U, forward if U is
//     an ancestor of V, cross otherwise.
//   * In an *undirected* graph, DFS only produces tree and back edges.
//
// Questions you may be asked:
//   * "Classify the edges of this CFG." Trace the DFS, keeping each node's
//     state and preorder number, as in the worked example.
//   * "How do you detect a cycle in a directed graph?" DFS, and look for
//     an edge to an Active (gray) node.
//   * "Why three states? Isn't 'visited' enough?" No: with only visited /
//     not visited you cannot tell a back edge (target on the current path)
//     from a cross or forward edge (target finished).
//   * "Is a DFS back edge the same as a loop back edge?" Careful with the
//     terms. In loop analysis, a "back edge" usually means an edge whose
//     target dominates its source (a natural loop's latch -> header; some
//     books call the DFS kind a "retreating" edge). For reducible CFGs the
//     two sets are the same, whatever the DFS order; for irreducible CFGs
//     they differ.
//
// Common mistakes:
//   * Classifying an edge after discovering its target, when the target's
//     state has already changed.
//   * Telling forward from cross by "visited" alone instead of comparing
//     preorder numbers.
//   * Assuming the classification is unique: it depends on the DFS order.
//
// REFERENCES
// ----------
//   * Cormen, Leiserson, Rivest, Stein. "Introduction to Algorithms",
//     chapter "Elementary Graph Algorithms", section on classification of
//     edges in depth-first search.
//   * Aho, Lam, Sethi, Ullman. "Compilers: Principles, Techniques, and
//     Tools" (2nd ed.), section 9.6 "Loops in Flow Graphs" (depth-first
//     spanning trees, back edges and reducibility).
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_FOUNDATIONS_ANALYSIS_EDGECLASSIFICATION_H
#define COMPALGO_FOUNDATIONS_ANALYSIS_EDGECLASSIFICATION_H

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/GraphTraits.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/IR/PassManager.h"
#include "llvm/Support/ErrorHandling.h"

namespace llvm {
class Function;
class raw_ostream;
} // namespace llvm

namespace compalgo {

/// The kind of an edge relative to the DFS tree.
enum class EdgeKind { Tree, Back, Forward, Cross };

/// "tree", "back", "forward" or "cross".
llvm::StringRef getEdgeKindName(EdgeKind Kind);

/// Every edge reachable from a graph's entry node, classified as a tree,
/// back, forward or cross edge by a depth-first search.
///
/// GraphT is the graph type, e.g. `llvm::Function *` for a CFG; GT supplies
/// the entry node and the successors of each node (see DFSOrder.h).
template <class GraphT, class GT = llvm::GraphTraits<GraphT>>
class EdgeClassification {
public:
  /// A node of the graph, e.g. `llvm::BasicBlock *` for a CFG.
  using NodeRef = typename GT::NodeRef;

  struct Edge {
    NodeRef From;
    NodeRef To;
    EdgeKind Kind;
  };

  explicit EdgeClassification(const GraphT &G) { runDFS(GT::getEntryNode(G)); }

  /// All classified edges, in the order DFS looked at them.
  llvm::ArrayRef<Edge> edges() const { return Edges; }

private:
  /// Iterator over the successors of a node.
  using SuccIterator = typename GT::ChildIteratorType;

  /// See THE BASIC IDEA above.
  enum class NodeState { Unvisited, Active, Finished };

  /// What DFS remembers about a discovered node.
  struct NodeInfo {
    NodeState State;
    unsigned PreorderNumber; // 0 for the entry, 1 for the next, ...
  };

  /// One active `dfs(Node)` call, exactly as in DFSOrder.h.
  struct StackFrame {
    NodeRef Node;
    SuccIterator NextSucc; // Next successor to look at.
    SuccIterator EndSucc;  // One past the last successor.
  };

  /// Unvisited nodes are simply not in Info yet.
  NodeState getState(NodeRef N) const {
    auto It = Info.find(N);
    return It == Info.end() ? NodeState::Unvisited : It->second.State;
  }

  void runDFS(NodeRef Entry) {
    llvm::SmallVector<StackFrame, 16> Stack;
    unsigned NextPreorderNumber = 0;

    // "Call" dfs(N): N becomes Active and gets the next preorder number.
    auto Discover = [&](NodeRef N) {
      Info[N] = {NodeState::Active, NextPreorderNumber++};
      Stack.push_back({N, GT::child_begin(N), GT::child_end(N)});
    };

    // "Return" from dfs(N) for the top frame's N: all of N's successors are
    // explored, so N is Finished and leaves the current DFS path.
    auto Finish = [&]() {
      Info[Stack.back().Node].State = NodeState::Finished;
      Stack.pop_back();
    };

    // The kind of edge From -> To, decided from To's state at the moment DFS
    // looks at the edge (see THE BASIC IDEA above).
    auto Classify = [&](NodeRef From, NodeRef To) {
      switch (getState(To)) {
      case NodeState::Unvisited:
        return EdgeKind::Tree;
      case NodeState::Active:
        return EdgeKind::Back;
      case NodeState::Finished:
        // Discovered after From means discovered while From was active, so
        // To lies in From's subtree.
        if (Info[To].PreorderNumber > Info[From].PreorderNumber)
          return EdgeKind::Forward;
        return EdgeKind::Cross;
      }
      llvm_unreachable("all node states are handled above");
    };

    Discover(Entry);
    while (!Stack.empty()) {
      StackFrame &Top = Stack.back();

      if (Top.NextSucc == Top.EndSucc) {
        Finish();
        continue;
      }

      // Look at the next edge, Top.Node -> Succ, and classify it *before*
      // discovering Succ: discovering changes Succ's state. As in DFSOrder.h,
      // advance the position before Discover, which may move Stack's
      // elements in memory and so invalidate `Top`.
      NodeRef Succ = *Top.NextSucc;
      ++Top.NextSucc;
      EdgeKind Kind = Classify(Top.Node, Succ);
      Edges.push_back({Top.Node, Succ, Kind});
      if (Kind == EdgeKind::Tree)
        Discover(Succ);
    }
  }

  llvm::SmallVector<Edge, 32> Edges;
  llvm::DenseMap<NodeRef, NodeInfo> Info; // Only discovered nodes are in it.
};

/// Analysis pass: edge classification of a function's CFG, with DFS starting
/// at the entry block. Other passes get the result with
/// `FAM.getResult<EdgeClassificationAnalysis>(F)`.
class EdgeClassificationAnalysis
    : public llvm::AnalysisInfoMixin<EdgeClassificationAnalysis> {
  friend llvm::AnalysisInfoMixin<EdgeClassificationAnalysis>;
  static llvm::AnalysisKey Key;

public:
  using Result = EdgeClassification<llvm::Function *>;
  Result run(llvm::Function &F, llvm::FunctionAnalysisManager &FAM);
};

/// Printer pass for EdgeClassificationAnalysis, run with
/// `opt -passes='print<edge-classification>'`.
class EdgeClassificationPrinterPass
    : public llvm::RequiredPassInfoMixin<EdgeClassificationPrinterPass> {
  llvm::raw_ostream &OS;

public:
  explicit EdgeClassificationPrinterPass(llvm::raw_ostream &OS) : OS(OS) {}
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_FOUNDATIONS_ANALYSIS_EDGECLASSIFICATION_H
