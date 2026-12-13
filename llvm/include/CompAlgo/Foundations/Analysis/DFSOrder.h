//===- DFSOrder.h - Depth-first search orderings ----------------*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Depth-first search (DFS) orderings of a graph: preorder, postorder and
// reverse postorder (RPO).
//
// WHAT
// ----
// A depth-first search starts at the entry node and always goes as deep as it
// can: from the current node it follows the first successor it has not seen
// yet, and only when a node has no unseen successors left does it back up to
// the node it came from. Every node reachable from the entry is
// *discovered* once (when DFS first reaches it) and *finished* once (when DFS
// backs out of it). Recording those two events gives two orderings:
//
//   preorder  - nodes in the order they are discovered.
//   postorder - nodes in the order they are finished.
//   RPO       - postorder read backwards.
//
// Nodes not reachable from the entry are never visited, so they appear in
// none of the orderings.
//
// WHY COMPILERS CARE
// ------------------
// RPO is the most used block ordering in a compiler's middle-end. In RPO,
// every block comes before all of its successors, except where an edge goes
// back to the top of a loop (a "back edge"). In other words, ignoring loops,
// a block's predecessors are always visited before the block itself.
//
//   * Forward dataflow problems (reaching definitions, constant propagation,
//     ...) compute a block's facts from its predecessors' facts, so visiting
//     blocks in RPO lets each block see up-to-date predecessor information
//     and the iteration converges in few passes.
//   * Backward problems (liveness) want the opposite: postorder.
//   * The Cooper-Harvey-Kennedy dominator algorithm numbers blocks in
//     postorder and iterates over them in RPO.
//
// WORKED EXAMPLE
// --------------
// Take this CFG. Successors are explored left to right, the order in which
// they appear in the terminator (`br i1 %c, label %then, label %else`).
//
//            entry
//            /   \
//         then   else
//            \   /
//            join
//
//   step  event              DFS stack           preorder so far
//   ----  -----------------  ------------------  ------------------------
//    1    discover entry     entry               entry
//    2    discover then      entry then          entry then
//    3    discover join      entry then join     entry then join
//    4    finish join        entry then          (postorder: join)
//    5    finish then        entry               (postorder: join then)
//    6    discover else      entry else          entry then join else
//         (else -> join: join already seen, skip it)
//    7    finish else        entry               (postorder: join then else)
//    8    finish entry       (empty)             (postorder: ... else entry)
//
//   preorder  = entry then join else
//   postorder = join then else entry
//   RPO       = entry else then join
//
// Note that in RPO `join` comes after both of its predecessors, `then` and
// `else`, while preorder visits `join` before `else`. That is exactly why
// dataflow uses RPO and not preorder.
//
// HOW
// ---
// The textbook DFS is recursive:
//
//   dfs(N):
//     mark N visited;  append N to preorder        // N discovered
//     for each successor S of N:
//       if S not visited: dfs(S)
//     append N to postorder                        // N finished
//
// Recursion keeps, for every node on the current path, "which successor do
// I look at next" on the native call stack. A function with a long chain of
// blocks can make that recursion deep enough to crash the compiler, so this
// implementation keeps the same information on an explicit stack instead.
// Each stack entry (StackFrame below) is exactly one active dfs(N) call:
// the node N plus the position of the next successor to look at. The two
// events of the recursive version become two small helpers:
//
//   Discover(N) - the "call" dfs(N): mark N visited, append it to the
//                 preorder, and push its frame.
//   Finish()    - the "return" from dfs(N) for the top frame's N: append N
//                 to the postorder and pop its frame.
//
// The loop then mimics the recursive version step by step:
//
//   * top frame has a successor left: take it and advance the position.
//     If it is unvisited, Discover it.
//   * top frame has no successors left: Finish it.
//
// Each node is pushed once and each edge is looked at once, so the cost is
// O(nodes + edges).
//
// GENERIC GRAPHS
// --------------
// The algorithm only needs two things from a graph: its entry node and the
// successors of a node. llvm::GraphTraits<G> is LLVM's standard way to
// provide those for a graph type G, so DFSOrder works on any graph that has
// GraphTraits: a function's CFG, the inverted CFG (Inverse<Function *>), a
// dominator tree, and so on. For a Function, nodes are BasicBlock pointers
// and the successors of a block are those of its terminator.
//
// LLVM's own versions of this are llvm::post_order() and
// llvm::ReversePostOrderTraversal in llvm/ADT/PostOrderIterator.h; in builds
// with assertions enabled, DFSOrderAnalysis checks its result against
// llvm::post_order().
//
// INTERVIEW NOTES
// ---------------
// Key facts:
//   * Preorder: order of discovery. Postorder: order of finishing. RPO:
//     postorder reversed. All three take O(nodes + edges) to compute.
//   * In RPO, every edge goes forward except back edges (see
//     EdgeClassification.h). For a graph without cycles (a DAG), RPO is
//     therefore a topological order: this is the DFS way to topologically
//     sort.
//   * Forward dataflow problems iterate in RPO; backward problems
//     (liveness) iterate in postorder.
//   * The orders are not unique: they depend on the order in which
//     successors are explored.
//
// Questions you may be asked:
//   * "Give the preorder, postorder and RPO of this CFG." Trace the DFS,
//     writing a node down when it is discovered (preorder) and when it is
//     finished (postorder), exactly as in the worked example.
//   * "Is RPO the same as preorder?" No. In the if/else example, preorder
//     visits join before else; RPO puts join after both of its
//     predecessors.
//   * "Why reverse postorder and not just postorder for forward dataflow?"
//     Forward problems need predecessors first; postorder puts successors
//     first, which suits backward problems.
//   * "Why write DFS iteratively in a compiler?" Recursion depth grows with
//     the longest path in the CFG, and huge generated functions can
//     overflow the native stack.
//   * "Can you get postorder from a plain stack of nodes, pushing all
//     successors at once?" Not directly: such a stack forgets when a node's
//     successors are all finished. Each stack entry must remember where it
//     is in its successor list (StackFrame above), or the node must be
//     pushed again as a "finish" marker.
//
// Common mistakes:
//   * Confusing RPO with preorder.
//   * Appending to the postorder when a node is discovered, not finished.
//   * Marking a node visited when it is popped instead of when it is
//     discovered, which visits nodes more than once.
//   * Forgetting that unreachable blocks are in none of the orders.
//
// REFERENCES
// ----------
//   * Cormen, Leiserson, Rivest, Stein. "Introduction to Algorithms",
//     chapter "Elementary Graph Algorithms" (depth-first search).
//   * Cooper, Torczon. "Engineering a Compiler", sections on iterative
//     dataflow analysis and why RPO speeds up convergence.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_FOUNDATIONS_ANALYSIS_DFSORDER_H
#define COMPALGO_FOUNDATIONS_ANALYSIS_DFSORDER_H

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/GraphTraits.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/PassManager.h"

namespace llvm {
class Function;
class raw_ostream;
} // namespace llvm

namespace compalgo {

/// Preorder, postorder and reverse postorder of a graph, computed once by a
/// depth-first search from the graph's entry node.
///
/// GraphT is the graph type, e.g. `llvm::Function *` for a CFG; GT supplies
/// the entry node and the successors of each node (see GENERIC GRAPHS above).
template <class GraphT, class GT = llvm::GraphTraits<GraphT>> class DFSOrder {
public:
  /// A node of the graph, e.g. `llvm::BasicBlock *` for a CFG.
  using NodeRef = typename GT::NodeRef;

  explicit DFSOrder(const GraphT &G) { runDFS(GT::getEntryNode(G)); }

  /// Nodes in the order DFS first reached them.
  llvm::ArrayRef<NodeRef> preorder() const { return Preorder; }

  /// Nodes in the order DFS finished them (all successors explored).
  llvm::ArrayRef<NodeRef> postorder() const { return Postorder; }

  /// Reverse postorder: postorder read from back to front. Returned as a
  /// reversed view of the postorder list, so nothing is copied.
  auto rpo() const { return llvm::reverse(Postorder); }

  /// True if N can be reached from the entry node, i.e. DFS visited it.
  bool isReachable(NodeRef N) const { return Visited.contains(N); }

private:
  /// Iterator over the successors of a node.
  using SuccIterator = typename GT::ChildIteratorType;

  /// One active `dfs(Node)` call of the recursive algorithm: the node being
  /// explored and which of its successors to look at next.
  struct StackFrame {
    NodeRef Node;
    SuccIterator NextSucc; // Next successor to look at.
    SuccIterator EndSucc;  // One past the last successor.
  };

  void runDFS(NodeRef Entry) {
    // SmallVector is LLVM's std::vector that keeps its first few elements
    // inline, avoiding a heap allocation for small sizes.
    llvm::SmallVector<StackFrame, 16> Stack;

    // "Call" dfs(N): N is discovered now, so it goes into the preorder and
    // gets a frame that starts at its first successor.
    auto Discover = [&](NodeRef N) {
      Visited.insert(N);
      Preorder.push_back(N);
      Stack.push_back({N, GT::child_begin(N), GT::child_end(N)});
    };

    // "Return" from dfs(N) for the node N of the top frame: all of N's
    // successors are explored, so N is finished. It goes into the postorder
    // and its frame is popped, which resumes the caller's frame below it.
    auto Finish = [&]() {
      Postorder.push_back(Stack.back().Node);
      Stack.pop_back();
    };

    Discover(Entry);
    while (!Stack.empty()) {
      StackFrame &Top = Stack.back();

      if (Top.NextSucc == Top.EndSucc) {
        Finish();
        continue;
      }

      // Look at the next successor. Advance the position *before* calling
      // Discover: Discover pushes onto Stack, which may move the vector's
      // elements to new memory, after which `Top` must not be used.
      NodeRef Succ = *Top.NextSucc;
      ++Top.NextSucc;
      if (!Visited.contains(Succ))
        Discover(Succ);
    }
  }

  llvm::SmallVector<NodeRef, 16> Preorder;
  llvm::SmallVector<NodeRef, 16> Postorder;
  llvm::DenseSet<NodeRef> Visited; // DenseSet is LLVM's fast hash set.
};

/// Analysis pass: DFS orderings of a function's CFG, starting at the entry
/// block. Other passes get the result with
/// `FAM.getResult<DFSOrderAnalysis>(F)`.
class DFSOrderAnalysis : public llvm::AnalysisInfoMixin<DFSOrderAnalysis> {
  friend llvm::AnalysisInfoMixin<DFSOrderAnalysis>;
  static llvm::AnalysisKey Key;

public:
  using Result = DFSOrder<llvm::Function *>;
  Result run(llvm::Function &F, llvm::FunctionAnalysisManager &FAM);
};

/// Printer pass for DFSOrderAnalysis, run with
/// `opt -passes='print<dfs-order>'`.
class DFSOrderPrinterPass
    : public llvm::RequiredPassInfoMixin<DFSOrderPrinterPass> {
  llvm::raw_ostream &OS;

public:
  explicit DFSOrderPrinterPass(llvm::raw_ostream &OS) : OS(OS) {}
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_FOUNDATIONS_ANALYSIS_DFSORDER_H
