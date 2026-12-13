//===- SCC.h - Strongly connected components (Tarjan) -----------*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Strongly connected components (SCCs) of a graph, found with Tarjan's
// algorithm: a single depth-first search (DFS).
//
// This builds on DFSOrder.h (DFS, preorder numbers) and
// EdgeClassification.h (the DFS tree, back and cross edges); reading those
// first helps.
//
// 1. WHAT IS A STRONGLY CONNECTED COMPONENT?
// ------------------------------------------
// In a directed graph, node B is *reachable* from node A if there is a path
// of edges from A to B (every node is reachable from itself).
//
// Two nodes A and B are *strongly connected* if each is reachable from the
// other: there is a path A -> ... -> B and a path B -> ... -> A. Put
// another way: A and B lie on a common cycle.
//
// A *strongly connected component* (SCC) is a largest possible group of
// nodes in which every two nodes are strongly connected. Every node belongs
// to exactly one SCC. A node that is on no cycle forms an SCC on its own (a
// "trivial" SCC).
//
// Example: a while loop in a CFG.
//
//   entry -> header
//   header -> body, exit        SCCs:  {entry}
//   body -> header                     {header, body}   <- the loop
//   exit                               {exit}
//
// header and body reach each other, so they are one SCC. entry reaches
// header, but header cannot get back to entry, so entry is alone; same for
// exit. In a CFG, every loop lies inside one SCC. An SCC is a single loop,
// several loops nested in each other, or an irreducible tangle of cycles.
//
// 2. THE CONDENSATION: SCCs FORM A DAG
// ------------------------------------
// Shrink every SCC to a single node, keeping an edge between two SCCs if
// any of their nodes were connected. The result, the *condensation* of the
// graph, never has a cycle: if two SCCs could reach each other, all their
// nodes would be strongly connected, so they would be one SCC. So any graph
// is "a DAG of SCCs": cycles only ever happen inside an SCC.
//
// For the example: {entry} -> {header, body} -> {exit}.
//
// 3. WHERE COMPILERS USE SCCs
// ---------------------------
//   * Call graphs. Functions that call each other recursively form an SCC of
//     the call graph. LLVM's interprocedural passes (the inliner, function
//     attribute inference, ...) run on the call graph one SCC at a time,
//     callees before callers ("bottom-up"), and treat a recursive SCC as a
//     unit. This is the CGSCC pass manager.
//   * Loops. SCCs find every cycle of a CFG, including irreducible ones
//     that the classic dominator-based loop finding cannot handle (see
//     EdgeClassification.h). Block frequency estimation, for example, uses
//     SCCs to deal with irreducible loops.
//   * Solving problems in order. Since the condensation is a DAG, a problem
//     can be solved SCC by SCC in topological order, iterating only inside
//     an SCC where cycles exist.
//
// LLVM's own implementation is llvm::scc_iterator (llvm/ADT/SCCIterator.h);
// in builds with assertions enabled, SCCAnalysis checks its result against
// it.
//
// 4. THE IDEA, STEP BY STEP
// -------------------------
// The question is how to find the SCCs with one DFS. Tarjan's answer comes
// in five steps.
//
// Step 1: every SCC has a root. Of the nodes in one SCC, call the one DFS
// discovers first the SCC's *root*. When DFS discovers the root, the other
// nodes of the SCC are still unvisited, and all of them are reachable from
// the root. So DFS will reach all of them before it finishes the root: the
// whole SCC lies inside the root's DFS subtree.
//
// The root's subtree can also hold other SCCs (whatever the SCC leads to).
// Those have their own roots deeper down. So: an SCC is its root's subtree,
// minus the subtrees of the deeper roots.
//
// Step 2: peel off SCCs with a stack. Keep a second stack, next to DFS's
// own stack, of *pending* nodes: push each node when it is discovered, and
// remove it only when its SCC is known. When DFS finishes a root, its
// subtree is completely explored and the deeper SCCs were already peeled
// off (their roots finished first), so the nodes left on the pending stack
// above the root are exactly the root's SCC. Pop them, root included: that
// is one SCC.
//
// So everything comes down to: when DFS finishes a node, is it a root?
//
// Step 3: recognize a root with the lowlink. Give each node a *lowlink*:
// the smallest preorder number of a pending node that the node's DFS
// subtree has an edge to (counting the node itself). Then, when DFS
// finishes node N:
//
//   lowlink(N) == preorder(N)  ->  N is a root.
//   lowlink(N) <  preorder(N)  ->  N is not a root.
//
// Why: if N's subtree has an edge to a pending node P discovered before N,
// then P can reach N (P is N's ancestor, or in the same unfinished SCC as
// one of N's ancestors, and ancestors reach N through tree edges), and N
// reaches P through that edge. So N is strongly connected to an older node
// and cannot be the first node of its SCC. If no such edge exists, nothing
// below N leads back out, so N's SCC starts at N.
//
// Step 4: compute the lowlink edge by edge. Start with lowlink(N) =
// preorder(N) when N is discovered, then lower it for each edge N -> S that
// DFS looks at (the edge kinds are from EdgeClassification.h):
//
//   S unvisited (tree edge): explore S first; when S finishes, take
//       lowlink(N) = min(lowlink(N), lowlink(S)). Whatever S's subtree can
//       reach, N's subtree (which contains it) can reach too.
//   S pending (back edge, or a forward/cross edge into an SCC still being
//       built): lowlink(N) = min(lowlink(N), preorder(S)).
//   S already in a finished SCC: ignore the edge. S's SCC is complete, so
//       S cannot reach back to N (else they would be in the same SCC). The
//       edge leads "out", and must not make N look like a non-root.
//
// Step 5: the output order. An SCC is popped when its root finishes, and
// every SCC it leads to was finished earlier. So SCCs come out *sinks
// first*: in reverse topological order of the condensation. For a call
// graph, that is the bottom-up, callees-first order the CGSCC pass manager
// wants.
//
// In the code, these steps become small helpers named after them:
// Discover(N), Finish(), and PopSCC(Root).
//
// 5. WORKED EXAMPLE
// -----------------
// A loop with two latches, guarded by an if:
//
//   block    successors, in terminator order
//   -----    -----------------------------------
//   entry -> h, s        (if p: run the loop, else s)
//   h     -> a, b        (loop header)
//   a     -> h           (latch 1)
//   b     -> a, exit     (goes to latch 1, or leaves the loop)
//   s     -> exit
//   exit                 (return)
//
// The SCCs are {exit}, {h, a, b}, {s} and {entry}. The trace below shows
// pre = preorder number, low = lowlink, and the pending stack (top on the
// right).
//
//   step  DFS looks at / does    rule applied              pending stack
//   ----  ---------------------  ------------------------  ----------------
//    1    discover entry         pre 0, low 0              entry
//    2    entry -> h (tree)      discover h: pre 1, low 1  entry h
//    3    h -> a (tree)          discover a: pre 2, low 2  entry h a
//    4    a -> h (back)          h pending: low(a)=1
//    5    finish a               low 1 < pre 2: not root;
//                                low(h)=min(1,1)=1
//    6    h -> b (tree)          discover b: pre 3, low 3  entry h a b
//    7    b -> a (cross)         a pending: low(b)=2
//    8    b -> exit (tree)       discover exit: pre 4      entry h a b exit
//    9    finish exit            low 4 == pre 4: ROOT
//                                pop SCC {exit}            entry h a b
//                                low(b)=min(2,4)=2
//   10    finish b               low 2 < pre 3: not root;
//                                low(h)=min(1,2)=1
//   11    finish h               low 1 == pre 1: ROOT
//                                pop SCC {h, a, b}         entry
//                                low(entry)=min(0,1)=0
//   12    entry -> s (tree)      discover s: pre 5, low 5  entry s
//   13    s -> exit (cross)      exit in finished SCC:
//                                ignore
//   14    finish s               low 5 == pre 5: ROOT
//                                pop SCC {s}               entry
//   15    finish entry           low 0 == pre 0: ROOT
//                                pop SCC {entry}           (empty)
//
// Things to see in the trace:
//   * Step 7: b -> a is a cross edge, but a is still pending, so it counts.
//     Without this rule low(b) would stay 3, b would look like a root at
//     step 10, and {b} would be popped as an SCC of its own. That would be
//     wrong: b -> a -> h -> b is a cycle.
//   * Step 13: s -> exit points to a node with a *smaller* preorder number
//     (4 < 5). Had we not ignored it, low(s) would become 4, s would not
//     look like a root, and s would wrongly be popped together with entry.
//   * Output order {exit}, {h, a, b}, {s}, {entry}: each SCC comes before
//     the SCCs that lead to it (sinks first).
//
// 6. THINGS TO NOTICE
// -------------------
//   * Each node is pushed and popped once and each edge looked at once:
//     O(nodes + edges), like a plain DFS.
//   * Inside one SCC, this implementation lists nodes in the order DFS
//     discovered them, so the root comes first.
//   * A trivial SCC (a single node) is a cycle only if the node has an edge
//     to itself; hasCycle() tells the two cases apart.
//   * Only nodes reachable from the entry are visited; blocks unreachable
//     in a CFG are in no SCC.
//   * Another well-known algorithm, Kosaraju's, finds SCCs with two DFS
//     runs, the second on the reversed graph. Tarjan's needs only one.
//
// 7. INTERVIEW NOTES
// ------------------
// Key facts:
//   * SCC: a largest set of nodes that can all reach each other. Every
//     node is in exactly one SCC; every cycle lies inside one SCC.
//   * The condensation (each SCC shrunk to one node) is a DAG.
//   * Tarjan: one DFS, O(nodes + edges), SCCs come out sinks first (reverse
//     topological order of the condensation).
//   * Kosaraju: two DFS runs, the second on the reversed graph in order of
//     decreasing finish time from the first. Also O(nodes + edges); simpler
//     to state, but needs the reversed graph and two passes.
//
// Questions you may be asked:
//   * "Find the SCCs of this graph." Trace Tarjan with pre, low and the
//     pending stack, as in the worked example.
//   * "What is the lowlink, and why does lowlink == preorder mean root?"
//     Step 3.
//   * "Why ignore edges into SCCs that are already finished?" Step 4 and
//     the s -> exit edge of the worked example: such an edge leads out of
//     the current SCC and would make a root look like a non-root.
//   * "How do you find recursive functions?" SCCs of the call graph: a
//     function is recursive if its SCC has a cycle (several functions, or
//     one that calls itself).
//   * "In what order does an inliner visit functions, and why SCCs?"
//     Bottom-up over call-graph SCCs (callees first), so a callee is
//     already optimized when it is inlined; mutually recursive functions
//     are handled together as one SCC.
//   * "Is an SCC of a CFG a loop?" Not necessarily one natural loop: nested
//     loops share one SCC, and an irreducible cycle is an SCC but not a
//     natural loop.
//
// Common mistakes:
//   * Not ignoring edges into finished SCCs.
//   * Forgetting to pass a child's lowlink up to its parent (the tree edge
//     rule).
//   * Popping only the root instead of everything above it on the pending
//     stack.
//   * Calling every trivial SCC a cycle: a single node is a cycle only
//     with a self-loop.
//
// REFERENCES
// ----------
//   * R. E. Tarjan. "Depth-first search and linear graph algorithms". SIAM
//     Journal on Computing, 1(2), 1972. The original algorithm.
//   * Cormen, Leiserson, Rivest, Stein. "Introduction to Algorithms",
//     chapter "Elementary Graph Algorithms", section "Strongly connected
//     components" (definitions, the condensation; Kosaraju's algorithm).
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_FOUNDATIONS_ANALYSIS_SCC_H
#define COMPALGO_FOUNDATIONS_ANALYSIS_SCC_H

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/GraphTraits.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/PassManager.h"

#include <algorithm>

namespace llvm {
class Function;
class raw_ostream;
} // namespace llvm

namespace compalgo {

/// The strongly connected components of a graph, computed once by Tarjan's
/// algorithm from the graph's entry node.
///
/// GraphT is the graph type, e.g. `llvm::Function *` for a CFG; GT supplies
/// the entry node and the successors of each node (see DFSOrder.h).
template <class GraphT, class GT = llvm::GraphTraits<GraphT>> class SCCInfo {
public:
  /// A node of the graph, e.g. `llvm::BasicBlock *` for a CFG.
  using NodeRef = typename GT::NodeRef;

  /// The nodes of one SCC, in the order DFS discovered them (root first).
  using SCC = llvm::SmallVector<NodeRef, 4>;

  explicit SCCInfo(const GraphT &G) { runDFS(GT::getEntryNode(G)); }

  /// All SCCs of the nodes reachable from the entry, sinks first (reverse
  /// topological order of the condensation; see step 5 above).
  llvm::ArrayRef<SCC> sccs() const { return SCCs; }

  /// True if the SCC contains a cycle: it has more than one node, or its
  /// single node has an edge to itself.
  static bool hasCycle(llvm::ArrayRef<NodeRef> Component) {
    if (Component.size() > 1)
      return true;
    NodeRef N = Component.front();
    return llvm::is_contained(
        llvm::make_range(GT::child_begin(N), GT::child_end(N)), N);
  }

private:
  /// Iterator over the successors of a node.
  using SuccIterator = typename GT::ChildIteratorType;

  /// What DFS remembers about a discovered node.
  struct NodeInfo {
    unsigned PreorderNumber;
    unsigned LowLink;
    bool IsPending; // On the pending stack: its SCC is not known yet.
  };

  /// One active `dfs(Node)` call, exactly as in DFSOrder.h.
  struct StackFrame {
    NodeRef Node;
    SuccIterator NextSucc; // Next successor to look at.
    SuccIterator EndSucc;  // One past the last successor.
  };

  void runDFS(NodeRef Entry) {
    llvm::SmallVector<StackFrame, 16> DFSStack;
    // Tarjan's stack (step 2): discovered nodes whose SCC is not known yet.
    llvm::SmallVector<NodeRef, 16> Pending;
    unsigned NextPreorderNumber = 0;

    // "Call" dfs(N): N gets the next preorder number, its lowlink starts at
    // that number (step 4), and it becomes pending (step 2).
    auto Discover = [&](NodeRef N) {
      unsigned Number = NextPreorderNumber++;
      Info[N] = {Number, Number, /*IsPending=*/true};
      Pending.push_back(N);
      DFSStack.push_back({N, GT::child_begin(N), GT::child_end(N)});
    };

    // Step 2: Root's SCC is Root and every node above it on the pending
    // stack. Pop them all. They come off in reverse discovery order, so
    // reverse them to list the root first.
    auto PopSCC = [&](NodeRef Root) {
      SCC Component;
      NodeRef N;
      do {
        N = Pending.pop_back_val();
        Info[N].IsPending = false;
        Component.push_back(N);
      } while (N != Root);
      std::reverse(Component.begin(), Component.end());
      SCCs.push_back(std::move(Component));
    };

    // "Return" from dfs(N) for the top frame's N. All of N's subtree is
    // explored, so N's lowlink is final: if N is a root (step 3), its SCC is
    // complete; pop it. Then pass N's lowlink up to its DFS parent, as the
    // tree edge rule of step 4 says.
    auto Finish = [&]() {
      NodeRef N = DFSStack.pop_back_val().Node;
      if (Info[N].LowLink == Info[N].PreorderNumber)
        PopSCC(N);
      if (!DFSStack.empty()) {
        NodeRef Parent = DFSStack.back().Node;
        Info[Parent].LowLink = std::min(Info[Parent].LowLink, Info[N].LowLink);
      }
    };

    Discover(Entry);
    while (!DFSStack.empty()) {
      StackFrame &Top = DFSStack.back();

      if (Top.NextSucc == Top.EndSucc) {
        Finish();
        continue;
      }

      // Look at the next edge, N -> Succ, and apply step 4. As in
      // DFSOrder.h, advance the position before Discover, which may move
      // DFSStack's elements in memory and so invalidate `Top`.
      NodeRef N = Top.Node;
      NodeRef Succ = *Top.NextSucc;
      ++Top.NextSucc;

      auto It = Info.find(Succ);
      if (It == Info.end()) {
        // Unvisited (tree edge): explore it. N's lowlink is updated from
        // Succ's when Succ finishes (see Finish).
        Discover(Succ);
      } else if (It->second.IsPending) {
        // Pending: Succ can reach N, so N's subtree reaches back to it.
        Info[N].LowLink = std::min(Info[N].LowLink, It->second.PreorderNumber);
      }
      // Otherwise Succ is in a finished SCC: ignore the edge.
    }
  }

  llvm::SmallVector<SCC, 8> SCCs;
  llvm::DenseMap<NodeRef, NodeInfo> Info; // Only discovered nodes are in it.
};

/// Analysis pass: the SCCs of a function's CFG, with DFS starting at the
/// entry block. Other passes get the result with
/// `FAM.getResult<SCCAnalysis>(F)`.
class SCCAnalysis : public llvm::AnalysisInfoMixin<SCCAnalysis> {
  friend llvm::AnalysisInfoMixin<SCCAnalysis>;
  static llvm::AnalysisKey Key;

public:
  using Result = SCCInfo<llvm::Function *>;
  Result run(llvm::Function &F, llvm::FunctionAnalysisManager &FAM);
};

/// Printer pass for SCCAnalysis, run with `opt -passes='print<scc>'`.
class SCCPrinterPass : public llvm::RequiredPassInfoMixin<SCCPrinterPass> {
  llvm::raw_ostream &OS;

public:
  explicit SCCPrinterPass(llvm::raw_ostream &OS) : OS(OS) {}
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_FOUNDATIONS_ANALYSIS_SCC_H
