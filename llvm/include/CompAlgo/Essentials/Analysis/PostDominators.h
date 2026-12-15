//===- PostDominators.h - Post-dominators on the reverse CFG ----*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Post-dominators: the mirror image of dominators. Where dominance asks
// "what must run on the way *in* to a block", post-dominance asks "what
// must run on the way *out* of it".
//
// This lesson adds no new algorithm. It reverses the CFG and runs the
// dominator code of layer 0 on it, unchanged: Cooper-Harvey-Kennedy
// (DominatorsCHK.h) for the idoms, and DomTree (DomTree.h) for the tree.
// The interesting part is what goes wrong when a CFG is simply reversed,
// and how to fix it.
//
// 1. WHAT IS POST-DOMINANCE?
// --------------------------
//   * B *post-dominates* A if every path from A to the function's exit
//     goes through B. Every block post-dominates itself.
//   * The *immediate post-dominator* ipdom(A) is the closest strict
//     post-dominator of A: every other strict post-dominator of A also
//     post-dominates ipdom(A).
//   * The edges ipdom(A) -> A form the *post-dominator tree*. Its root is
//     the exit.
//
// Compare with dominance: "every path from the entry to B goes through A".
// Swap "entry" with "exit" and "to" with "from", and the one becomes the
// other. The paths from A to the exit in the CFG are exactly the paths from
// the exit to A in the *reverse* CFG, the CFG with every edge turned
// around. So:
//
//   B post-dominates A in the CFG  <=>  B dominates A in the reverse CFG.
//
// Any dominator algorithm computes post-dominators, if it is given the
// reverse CFG and starts from the exit.
//
// 2. WHY COMPILERS CARE
// ---------------------
//   * Control dependence (layer 2): B is control dependent on a branch if
//     the branch decides whether B runs. It is computed as the dominance
//     frontier of the reverse CFG, i.e. from the post-dominator tree.
//   * Aggressive dead code elimination (layer 2) keeps a branch only if
//     some useful code is control dependent on it.
//   * "If A runs, B runs after it": B post-dominates A. Code can be sunk
//     from A to B, or a check moved, without running it on paths where it
//     did not run before.
//   * Single-entry single-exit regions: A dominates B and B post-dominates
//     A. GPU compilers structure control flow region by region
//     (StructurizeCFG), and RegionInfo is built on exactly this test.
//
// 3. THE ALGORITHM, AND THREE PROBLEMS WITH REVERSING A CFG
// ---------------------------------------------------------
// The plan: build the reverse CFG, then run CHKDominators and DomTree on
// it. Both are templates over the graph (llvm::GraphTraits), which is why
// they were written that way in layer 0. Reversing a CFG brings three
// problems:
//
//   a. Many exits. A CFG has one entry but may have many exits: every
//      `ret`, and every `unreachable` (a block with no successors). A
//      dominator algorithm needs a single start node. The fix: add a
//      *virtual exit* node, with an edge to it from every block that has no
//      successors. It is the root of the post-dominator tree. When two
//      returns share no post-dominator, their ipdom is the virtual exit.
//
//   b. Blocks that never reach an exit: an infinite loop such as
//      `loop: br label %loop`. In the reverse CFG, no path from the
//      exit reaches them, just like unreachable blocks for dominators. Here
//      they get no post-dominators; the analysis lists them.
//      LLVM's PostDominatorTree instead connects each such region to the
//      virtual exit by an extra edge, from a block it picks inside the
//      region, so that every block is in the tree. The choice is a
//      heuristic, and it changes the answer for blocks that can go either
//      way (see the test with an infinite loop). Remember the problem and
//      the two possible answers; the details of LLVM's choice are rarely
//      asked.
//
//   c. Unreachable code. A block that the entry cannot reach, but that
//      reaches a `ret`, *is* in the post-dominator tree: the reverse CFG
//      starts from the exits, not from the entry. LLVM's tree includes it
//      too.
//
// So the code (ReverseCFG below) builds one node per block plus the
// virtual exit. A CFG edge A -> B becomes a reverse edge B -> A, and every
// block without successors gets a reverse edge from the virtual exit.
// GraphTraits make the reverse CFG look like any other graph, and the
// dominator code runs on it as is.
//
// Cost: the same as for dominators, plus O(blocks + edges) to build the
// reverse CFG.
//
// 4. WORKED EXAMPLE
// -----------------
// An if/else where the else side may return early:
//
//   entry: br i1 %c, label %then, label %else
//   then:  br label %join
//   else:  br i1 %d, label %join, label %early
//   join:  ret void
//   early: ret void
//
// The reverse CFG (blocks in function order, edges turned around):
//
//   <virtual exit> -> join, early      (the two blocks without successors)
//   join  -> then, else                (from then -> join, else -> join)
//   early -> else
//   then  -> entry
//   else  -> entry
//
// DFS from the virtual exit: exit, join, then, entry, else, early.
// Postorder: entry then else join early exit. RPO, numbered 0 to 5:
//   exit(0) early(1) join(2) else(3) then(4) entry(5).
//
// CHK, first pass. The "predecessors" in the reverse CFG are the CFG
// successors (and the virtual exit, for join and early):
//   early: reverse preds {exit}            -> ipdom exit
//   join:  reverse preds {exit}            -> ipdom exit
//   else:  reverse preds {join, early}     -> intersect(2, 1): 2 -> 0,
//                                             1 -> 0               -> exit
//   then:  reverse preds {join}            -> ipdom join
//   entry: reverse preds {then, else}      -> intersect(4, 3): 4 -> 2 -> 0,
//                                             3 -> 0               -> exit
// The second pass changes nothing. The post-dominator tree:
//
//   <virtual exit>
//     %early
//     %join
//       %then
//     %else
//     %entry
//
// join post-dominates then: after then, join always runs. It does not
// post-dominate else, which may return early, nor entry. No real block
// post-dominates entry: there are two ways out of the function.
//
// 5. DOMINANCE VS POST-DOMINANCE
// ------------------------------
//   * Not symmetric: A dominating B does not make B post-dominate A. In
//     the example, entry dominates join, but join does not post-dominate
//     entry.
//   * "B post-dominates A" means "B runs after A on every path that
//     reaches the exit". A path may never get there: an infinite loop, or
//     a call that never returns (exit(), abort(), an exception). LLVM IR
//     does not model those as CFG edges, so post-dominance is about the
//     CFG, not about every possible execution.
//   * The dominator tree always has one real root, the entry. The
//     post-dominator tree's root is the virtual exit, and with one return
//     block that block is its only child.
//
// 6. INTERVIEW NOTES
// ------------------
// Key facts:
//   * B post-dominates A: every path from A to the exit goes through B.
//   * Post-dominators are dominators of the reverse CFG, from the exit.
//   * Several exits: add a virtual exit node, the root of the tree.
//   * Infinite loops never reach the exit: either they get no
//     post-dominators (here), or the compiler adds a fake edge to the
//     virtual exit (LLVM).
//   * Control dependence = dominance frontiers on the reverse CFG.
//
// Questions you may be asked:
//   * "Define post-dominance. How do you compute it?" Sections 1 and 3:
//     reverse the edges, run your dominator algorithm from the exit.
//   * "The function has several returns. What is the root?" A virtual exit
//     node, problem a.
//   * "What about infinite loops?" Problem b, and its two answers.
//   * "What are post-dominators used for?" Section 2; control dependence
//     is the expected answer.
//   * "If A dominates B, does B post-dominate A?" No, section 5.
//   * "How do you find a single-entry single-exit region?" A dominates B
//     and B post-dominates A.
//
// Common mistakes:
//   * Starting the reverse DFS from one return block only, and missing the
//     blocks that reach only the other ones.
//   * Forgetting the blocks ending in `unreachable`: they are exits too.
//   * Using the CFG's predecessors where the algorithm wants the
//     *reverse* CFG's predecessors, i.e. the CFG's successors.
//   * Assuming that a post-dominator runs whenever the block runs: not if
//     the program never reaches the exit (section 5).
//
// REFERENCES
// ----------
//   * Cooper, Torczon. "Engineering a Compiler", section on dominance;
//     post-dominance in the chapter on dead code elimination.
//   * Ferrante, Ottenstein, Warren. "The Program Dependence Graph and Its
//     Use in Optimization", TOPLAS 1987: control dependence from
//     post-dominators.
//   * LLVM: llvm/include/llvm/Analysis/PostDominators.h, and the roots of
//     the post-dominator tree in llvm/Support/GenericDomTreeConstruction.h
//     (FindRoots).
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_ESSENTIALS_ANALYSIS_POSTDOMINATORS_H
#define COMPALGO_ESSENTIALS_ANALYSIS_POSTDOMINATORS_H

#include "CompAlgo/Foundations/Analysis/DomTree.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/GraphTraits.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/PassManager.h"

#include <memory>

namespace llvm {
class BasicBlock;
class Function;
class raw_ostream;
} // namespace llvm

namespace compalgo {

/// The reverse CFG of a function, plus a virtual exit node (section 3).
class ReverseCFG {
public:
  /// A node: a block, or the virtual exit. The edges are those of the
  /// reverse CFG: Succs are the block's CFG predecessors, Preds its CFG
  /// successors.
  struct Node {
    llvm::BasicBlock *Block = nullptr; // Null for the virtual exit.
    llvm::SmallVector<Node *, 2> Succs;
    llvm::SmallVector<Node *, 2> Preds;
  };

  explicit ReverseCFG(llvm::Function &F);

  /// The virtual exit: the entry of the reverse CFG.
  Node *getExit() const { return Nodes.front().get(); }

  /// The node of \p BB.
  Node *getNode(const llvm::BasicBlock *BB) const { return NodeFor.lookup(BB); }

private:
  // Each node lives in its own heap allocation, so a Node * stays valid
  // when the ReverseCFG is moved (e.g. returned from an analysis).
  llvm::SmallVector<std::unique_ptr<Node>, 16> Nodes; // Nodes[0]: exit.
  llvm::DenseMap<const llvm::BasicBlock *, Node *> NodeFor;
};

} // namespace compalgo

// GraphTraits: how LLVM's generic graph code (and ours: DFSOrder,
// CHKDominators) walks a graph. The first two give the successors of a node
// and the entry of the graph; the Inverse one gives the predecessors.
namespace llvm {
template <> struct GraphTraits<compalgo::ReverseCFG::Node *> {
  using NodeRef = compalgo::ReverseCFG::Node *;
  using ChildIteratorType = SmallVectorImpl<NodeRef>::iterator;
  static ChildIteratorType child_begin(NodeRef N) { return N->Succs.begin(); }
  static ChildIteratorType child_end(NodeRef N) { return N->Succs.end(); }
};

template <>
struct GraphTraits<compalgo::ReverseCFG *>
    : GraphTraits<compalgo::ReverseCFG::Node *> {
  static NodeRef getEntryNode(compalgo::ReverseCFG *G) { return G->getExit(); }
};

template <> struct GraphTraits<Inverse<compalgo::ReverseCFG::Node *>> {
  using NodeRef = compalgo::ReverseCFG::Node *;
  using ChildIteratorType = SmallVectorImpl<NodeRef>::iterator;
  static ChildIteratorType child_begin(NodeRef N) { return N->Preds.begin(); }
  static ChildIteratorType child_end(NodeRef N) { return N->Preds.end(); }
};
} // namespace llvm

namespace compalgo {

/// The post-dominator tree of a function: the dominator tree of its reverse
/// CFG, rooted at the virtual exit.
class PostDomTree {
public:
  using Node = ReverseCFG::Node;

  explicit PostDomTree(llvm::Function &F);

  /// False if no path leads from \p BB to an exit (problem b): then BB has
  /// no post-dominators and is in no query below.
  bool reachesExit(const llvm::BasicBlock *BB) const {
    return Tree.contains(RCFG.getNode(BB));
  }

  /// The immediate post-dominator of \p BB; null if it is the virtual exit
  /// or BB does not reach an exit.
  llvm::BasicBlock *getIPDom(const llvm::BasicBlock *BB) const {
    if (!reachesExit(BB))
      return nullptr;
    return Tree.getIDom(RCFG.getNode(BB))->Block;
  }

  /// True if \p A post-dominates \p B. O(1), by the DFS intervals of
  /// DomTree.
  bool postDominates(const llvm::BasicBlock *A,
                     const llvm::BasicBlock *B) const {
    return Tree.dominates(RCFG.getNode(A), RCFG.getNode(B));
  }

  /// The reverse CFG and its dominator tree, for clients that walk the
  /// tree (control dependence, in layer 2).
  const ReverseCFG &reverseCFG() const { return RCFG; }
  const DomTree<Node *> &tree() const { return Tree; }

private:
  ReverseCFG RCFG; // Declared first: Tree is built from it.
  DomTree<Node *> Tree;
};

/// Analysis pass: the post-dominator tree of a function. In builds with
/// assertions enabled, checks it against llvm::PostDominatorTree.
class PostDominatorsAnalysis
    : public llvm::AnalysisInfoMixin<PostDominatorsAnalysis> {
  friend llvm::AnalysisInfoMixin<PostDominatorsAnalysis>;
  static llvm::AnalysisKey Key;

public:
  using Result = PostDomTree;
  Result run(llvm::Function &F, llvm::FunctionAnalysisManager &FAM);
};

/// Prints the tree: `opt -passes='print<post-dom>'`.
class PostDominatorsPrinterPass
    : public llvm::OptionalPassInfoMixin<PostDominatorsPrinterPass> {
  llvm::raw_ostream &OS;

public:
  explicit PostDominatorsPrinterPass(llvm::raw_ostream &OS) : OS(OS) {}
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_ESSENTIALS_ANALYSIS_POSTDOMINATORS_H
