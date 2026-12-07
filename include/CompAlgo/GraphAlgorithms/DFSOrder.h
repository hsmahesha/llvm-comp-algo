//===- DFSOrder.h - Depth-first search orderings ----------------*- C++ -*-===//
//
// Depth-first search from a graph's entry node, recording the preorder and
// postorder in which nodes are visited; reverse postorder (RPO) is derived
// from the postorder.
//
// The traversal is generic over llvm::GraphTraits, so it works on a Function's
// CFG, its inverse, a DominatorTree, a CallGraph, ...
//
// Successors are explored in GraphTraits child order, i.e. the result matches
// a recursive DFS. For a CFG, RPO is a topological order of the graph with
// back edges removed; it is the visiting order of choice for forward dataflow
// problems and the iterative dominator algorithm.
//
// The implementation is iterative (explicit stack), so deep CFGs cannot
// overflow the native stack.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_GRAPHALGORITHMS_DFSORDER_H
#define COMPALGO_GRAPHALGORITHMS_DFSORDER_H

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/GraphTraits.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/PassManager.h"

#include <tuple>

namespace llvm {
class Function;
class BasicBlock;
class raw_ostream;
} // namespace llvm

namespace compalgo {

template <class GraphT, class GT = llvm::GraphTraits<GraphT>> class DFSOrder {
public:
  using NodeRef = typename GT::NodeRef;

  explicit DFSOrder(const GraphT &G) { compute(GT::getEntryNode(G)); }

  /// Nodes in the order they were first discovered.
  llvm::ArrayRef<NodeRef> preorder() const { return Pre; }

  /// Nodes in the order they were finished (all successors explored).
  llvm::ArrayRef<NodeRef> postorder() const { return Post; }

  /// Postorder reversed.
  auto rpo() const { return llvm::reverse(Post); }

  /// Only nodes reachable from the entry are visited.
  bool isReachable(NodeRef N) const { return Visited.contains(N); }

private:
  using ChildIt = typename GT::ChildIteratorType;

  void compute(NodeRef Entry) {
    // Each stack entry is a node plus the range of its not-yet-explored
    // successors, which is exactly the state a recursive DFS keeps on the
    // native stack.
    llvm::SmallVector<std::tuple<NodeRef, ChildIt, ChildIt>, 16> Stack;

    auto Discover = [&](NodeRef N) {
      Visited.insert(N);
      Pre.push_back(N);
      Stack.emplace_back(N, GT::child_begin(N), GT::child_end(N));
    };

    Discover(Entry);
    while (!Stack.empty()) {
      auto &[N, It, End] = Stack.back();
      if (It == End) {
        Post.push_back(N);
        Stack.pop_back();
        continue;
      }
      NodeRef Succ = *It++;
      if (!Visited.contains(Succ))
        Discover(Succ); // May reallocate Stack; N/It/End are not used after.
    }
  }

  llvm::SmallVector<NodeRef, 16> Pre;
  llvm::SmallVector<NodeRef, 16> Post;
  llvm::DenseSet<NodeRef> Visited;
};

/// DFS orderings of a function's CFG, starting at the entry block.
class DFSOrderAnalysis : public llvm::AnalysisInfoMixin<DFSOrderAnalysis> {
  friend llvm::AnalysisInfoMixin<DFSOrderAnalysis>;
  static llvm::AnalysisKey Key;

public:
  using Result = DFSOrder<llvm::Function *>;
  Result run(llvm::Function &F, llvm::FunctionAnalysisManager &FAM);
};

/// Printer pass: opt -passes='print<dfs-order>'.
class DFSOrderPrinterPass
    : public llvm::RequiredPassInfoMixin<DFSOrderPrinterPass> {
  llvm::raw_ostream &OS;

public:
  explicit DFSOrderPrinterPass(llvm::raw_ostream &OS) : OS(OS) {}
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_GRAPHALGORITHMS_DFSORDER_H
