//===- DominatorsIterative.h - Dominators by iterative dataflow -*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Dominators, computed from first principles: turn the definition into an
// equation, and solve the equation by iterative dataflow analysis.
//
// This is part 1 of 2. Part 2, DominatorsCHK.h, computes the same result
// with the Cooper-Harvey-Kennedy algorithm, which is this same iteration with
// a much cheaper representation. Both build on DFSOrder.h (reverse
// postorder) and EdgeClassification.h (back edges).
//
// 1. WHAT IS DOMINANCE?
// ---------------------
// In a CFG, block D *dominates* block N if every path from the entry block
// to N goes through D. In other words: there is no way to reach N without
// passing through D first.
//
//   * Every block dominates itself (the path to N ends at N).
//   * The entry block dominates every block (every path starts there).
//   * D *strictly dominates* N if D dominates N and D != N.
//
// Example, an if/else:
//
//            entry
//            /   \
//         then   else       entry dominates all four blocks.
//            \   /          then does NOT dominate join: the path
//            join           entry -> else -> join avoids it.
//
//   Dom(entry) = {entry}           Dom(then) = {entry, then}
//   Dom(else)  = {entry, else}     Dom(join) = {entry, join}
//
// Dom(N), the set of all blocks that dominate N, is N's *dominator set*.
//
// THE DOMINATOR TREE. The strict dominators of N are always ordered one
// after another along every path to N (if D1 and D2 both dominate N, one of
// them dominates the other). So among them there is exactly one that is
// closest to N: N's *immediate dominator*, idom(N). Every reachable block
// except the entry has exactly one idom. Drawing an edge idom(N) -> N for
// every block gives a tree rooted at the entry, the *dominator tree*:
//
//         entry            Dom(N) is exactly the path from the root to N
//        /  |  \           in this tree. For join that is entry -> join,
//    then else join        so Dom(join) = {entry, join}.
//
// Note that the dominator tree is not the CFG: join's idom is entry, even
// though join's predecessors are then and else.
//
// 2. WHERE COMPILERS USE DOMINATORS
// ---------------------------------
// The dominator tree is one of the most used analyses in any optimizing
// compiler (llvm::DominatorTree in LLVM).
//
//   * SSA form. In SSA, every use of a value must be dominated by its
//     definition: whichever way the program reaches the use, the value has
//     been computed. LLVM's IR verifier checks exactly this. Building SSA
//     (where to put phi nodes) uses dominance frontiers, computed from the
//     dominator tree.
//   * Loops. A back edge T -> H whose target H dominates its source T is a
//     loop's latch -> header edge (a "natural loop"); LoopInfo finds loops
//     this way. A CFG in which every back edge is like this is reducible
//     (see EdgeClassification.h).
//   * Optimizations. Common subexpression elimination and GVN may replace a
//     computation by an earlier equal one only if the earlier one
//     dominates it; LICM and other code motion check dominance to move code
//     safely.
//
// 3. FROM THE DEFINITION TO AN EQUATION
// -------------------------------------
// Take a block N other than the entry. Every path to N enters N through one
// of N's predecessors. So a block D != N is on every path to N exactly when
// D is on every path to each predecessor P of N, i.e. when D dominates all
// of N's predecessors. Adding N itself (it always dominates itself):
//
//   Dom(entry) = {entry}
//   Dom(N)     = {N}  U  (intersection of Dom(P) over all predecessors P)
//
// (Below, U is set union and n is set intersection.)
//
// 4. SOLVING THE EQUATION BY ITERATION
// ------------------------------------
// In a loop, the equations depend on each other in a circle: the header's
// set needs the latch's set, which needs the header's set. So we cannot
// just compute them in some order once. Instead:
//
//   a. start with a guess for every set,
//   b. recompute every set from the equation using the current guesses,
//   c. repeat until a whole pass changes nothing (a "fixed point").
//
// This is *iterative dataflow analysis*, the same scheme used for liveness,
// reaching definitions, constant propagation and more. Two choices make it
// work:
//
// The initial guess: start every set (except the entry's) as ALL blocks.
// The equation only ever intersects, so sets can only shrink; starting from
// "too big" lets them shrink down to the right answer. Starting from the
// empty set instead gives a wrong answer. Try it on a while loop with
// header H, preds entry and the latch L:
//
//   Dom(H) = {H} U (Dom(entry) n Dom(L)) = {H} U ({entry} n {}) = {H}
//
// The empty guess for L wipes entry out of Dom(H), and nothing ever puts it
// back: every later pass computes {H} again, although entry clearly
// dominates H.
//
// The visiting order: visit blocks in reverse postorder (DFSOrder.h). Then
// every predecessor of a block is visited before the block, except along
// back edges (EdgeClassification.h). So most blocks already see their
// predecessors' updated sets in the same pass, and the iteration converges
// in a few passes; usually two for typical CFGs: one that computes the
// answer and one that confirms nothing changes.
//
// Unreachable predecessors are skipped: no path from the entry passes
// through them, so they say nothing about dominance. Unreachable blocks get
// no dominator set at all.
//
// 5. FROM THE SETS TO THE TREE
// ----------------------------
// The strict dominators of N form a chain, and idom(N) is the last one in
// the chain, the one dominated by all the others. So Dom(idom(N)) is Dom(N)
// minus N itself:
//
//   idom(N) = the strict dominator D of N with |Dom(D)| == |Dom(N)| - 1.
//
// 6. REPRESENTING THE SETS
// ------------------------
// Number the reachable blocks 0, 1, 2, ... in reverse postorder (the entry
// is 0) and store each set as a bit vector with one bit per block: bit i is
// set if block i is in the set. Intersection is then a bitwise AND, and
// "ALL blocks" is a vector of ones.
//
// The cost: N blocks need N sets of N bits, O(N^2) memory, and every
// visit of a block ANDs whole sets together. That is fine for small
// functions but wasteful for big ones. Part 2 (DominatorsCHK.h) keeps the
// same iteration but stores only one idom per block.
//
// In the code, the steps above become three methods named after them:
// numberBlocksInRPO(), solveDomEquations() and findIDoms().
//
// 7. WORKED EXAMPLE
// -----------------
// A loop whose body is an if/else: `do { if (p) b(); else c(); } while (q);`
//
//   block    successors, in terminator order
//   -----    -----------------------------------
//   entry -> a
//   a     -> b, c        (loop header: if p)
//   b     -> d
//   c     -> d
//   d     -> a, exit     (loop latch: while q)
//   exit                 (return)
//
// Reverse postorder: entry a c b d exit. ALL = {entry a b c d exit}.
//
//   Initial guess: Dom(entry) = {entry}; every other set = ALL.
//
//   Pass 1 (in RPO):
//     a:    {a} U (Dom(entry) n Dom(d)) = {a} U ({entry} n ALL)
//                                       = {entry a}              changed
//     c:    {c} U Dom(a)                = {entry a c}            changed
//     b:    {b} U Dom(a)                = {entry a b}            changed
//     d:    {d} U (Dom(b) n Dom(c))     = {d} U {entry a}
//                                       = {entry a d}            changed
//     exit: {exit} U Dom(d)             = {entry a d exit}       changed
//
//   Pass 2:
//     a:    {a} U ({entry} n {entry a d}) = {entry a}            same
//     c, b, d, exit: same as pass 1.                         -> fixed point
//
// Notice in pass 1 how the guess ALL for d (not visited yet, it is a's
// predecessor along the back edge d -> a) does no harm: intersecting with
// ALL changes nothing.
//
// Immediate dominators (step 5) and the dominator tree:
//
//   idom(a) = entry, idom(b) = a, idom(c) = a,        entry
//   idom(d) = a,     idom(exit) = d                     |
//                                                       a
//   d's idom is a, not b or c: d can be reached       / | \
//   through either branch.                           c  b  d
//                                                          |
//                                                         exit
//
// 8. INTERVIEW NOTES
// ------------------
// Key facts:
//   * D dominates N: every path from entry to N goes through D. Dominance
//     is reflexive (N dom N), transitive, and antisymmetric.
//   * Every reachable block except the entry has a unique idom; the idoms
//     form the dominator tree; Dom(N) is the tree path from entry to N.
//   * Post-dominance is the mirror image: P post-dominates N if every path
//     from N to the exit goes through P. Computed by the same algorithm on
//     the reversed CFG, starting from the exit.
//
// Questions you may be asked:
//   * "Compute the dominators / draw the dominator tree of this CFG." Write
//     down the RPO, start from ALL, and apply the equation pass by pass,
//     exactly as in the worked example.
//   * "Why initialize to ALL and not to the empty set?" See section 4: the
//     sets only shrink, and the empty guess gets stuck on a wrong answer in
//     loops.
//   * "Why visit in reverse postorder?" Predecessors (except along back
//     edges) are then updated before the block, so the iteration converges
//     in few passes. Any order gives the correct answer, just slower.
//   * "Does it always terminate?" Yes: sets only shrink, and they cannot
//     shrink forever.
//   * "Isn't one pass in RPO enough?" Not always. In an irreducible CFG a
//     block can be visited before a predecessor that removes a dominator
//     from its set; see the test irreducible_needs_third_pass in
//     test/Foundations/Analysis/dominators.ll, which needs three passes.
//   * "What is the complexity?" Each pass does O(E) set intersections of
//     O(N) bits each; the number of passes is small in practice (bounded
//     by the loop structure of the CFG). Memory is O(N^2) bits.
//   * "Where are dominators used?" SSA construction and the SSA rule that
//     definitions dominate uses, natural loops, GVN/CSE, code motion.
//
// Common mistakes:
//   * Initializing the sets to empty (wrong answer in loops).
//   * Forgetting N itself in Dom(N).
//   * Including unreachable predecessors in the intersection.
//   * Thinking "D can reach N" means "D dominates N": in the if/else
//     example, then reaches join but does not dominate it.
//
// REFERENCES
// ----------
//   * Aho, Lam, Sethi, Ullman. "Compilers: Principles, Techniques, and
//     Tools" (2nd ed.), section 9.6.1 "Dominators".
//   * Cooper, Torczon. "Engineering a Compiler", section on dominance and
//     iterative dataflow analysis.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_FOUNDATIONS_ANALYSIS_DOMINATORSITERATIVE_H
#define COMPALGO_FOUNDATIONS_ANALYSIS_DOMINATORSITERATIVE_H

#include "CompAlgo/Foundations/Analysis/DFSOrder.h"

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/BitVector.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/GraphTraits.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/PassManager.h"

namespace llvm {
class Function;
class raw_ostream;
} // namespace llvm

namespace compalgo {

/// Dominators of a graph, computed by iterative dataflow analysis over
/// dominator sets.
///
/// GraphT is the graph type, e.g. `llvm::Function *` for a CFG; GT supplies
/// the entry node and the successors of each node (see DFSOrder.h). The
/// predecessors of a node come from `llvm::GraphTraits<llvm::Inverse<...>>`
/// of the node type, which LLVM provides for basic blocks.
template <class GraphT, class GT = llvm::GraphTraits<GraphT>>
class IterativeDominators {
public:
  /// A node of the graph, e.g. `llvm::BasicBlock *` for a CFG.
  using NodeRef = typename GT::NodeRef;

  explicit IterativeDominators(const GraphT &G) {
    numberBlocksInRPO(G);
    solveDomEquations();
    findIDoms();
  }

  /// The reachable nodes in reverse postorder; the entry comes first.
  llvm::ArrayRef<NodeRef> nodesInRPO() const { return RPO; }

  /// True if N is reachable from the entry.
  bool isReachable(NodeRef N) const { return RPONumber.contains(N); }

  /// True if A dominates B. Unreachable nodes neither dominate nor are
  /// dominated.
  bool dominates(NodeRef A, NodeRef B) const {
    if (!isReachable(A) || !isReachable(B))
      return false;
    return DomSet[RPONumber.lookup(B)].test(RPONumber.lookup(A));
  }

  /// The immediate dominator of N; null for the entry and unreachable nodes.
  NodeRef getIDom(NodeRef N) const {
    return isReachable(N) ? IDom[RPONumber.lookup(N)] : NodeRef();
  }

  /// How many passes the iteration made, the last of which changed nothing.
  unsigned getNumPasses() const { return NumPasses; }

private:
  /// Step 6: number the reachable nodes 0, 1, 2, ... in reverse postorder.
  /// The numbers are the bit positions in the dominator sets.
  void numberBlocksInRPO(const GraphT &G) {
    DFSOrder<GraphT, GT> DFS(G);
    for (NodeRef N : DFS.rpo()) {
      RPONumber[N] = RPO.size();
      RPO.push_back(N);
    }
  }

  /// Step 4: start from the initial guess and apply the equation of step 3
  /// to every node, in reverse postorder, until a pass changes nothing.
  void solveDomEquations() {
    unsigned NumNodes = RPO.size();

    // Initial guess: Dom(entry) = {entry}, every other set = ALL.
    DomSet.assign(NumNodes, llvm::BitVector(NumNodes, /*t=*/true));
    DomSet[0].reset();
    DomSet[0].set(0);

    bool Changed = true;
    while (Changed) {
      Changed = false;
      ++NumPasses;
      // Node 0 is the entry, whose set is fixed.
      for (unsigned N = 1; N < NumNodes; ++N) {
        // Dom(N) = {N} U (intersection of Dom(P) over all predecessors P).
        llvm::BitVector NewSet(NumNodes, /*t=*/true);
        for (NodeRef Pred : llvm::children<llvm::Inverse<NodeRef>>(RPO[N])) {
          auto It = RPONumber.find(Pred);
          if (It == RPONumber.end())
            continue; // Unreachable predecessor: skip it.
          NewSet &= DomSet[It->second];
        }
        NewSet.set(N);

        if (NewSet != DomSet[N]) {
          DomSet[N] = std::move(NewSet);
          Changed = true;
        }
      }
    }
  }

  /// Step 5: idom(N) is the strict dominator D of N with
  /// |Dom(D)| == |Dom(N)| - 1.
  void findIDoms() {
    IDom.assign(RPO.size(), NodeRef());
    for (unsigned N = 1; N < RPO.size(); ++N) {
      unsigned Size = DomSet[N].count();
      for (unsigned D : DomSet[N].set_bits())
        if (D != N && DomSet[D].count() == Size - 1)
          IDom[N] = RPO[D];
    }
  }

  llvm::SmallVector<NodeRef, 16> RPO;            // Number -> node.
  llvm::DenseMap<NodeRef, unsigned> RPONumber;   // Node -> number.
  llvm::SmallVector<llvm::BitVector, 16> DomSet; // Dom(N), indexed by number.
  llvm::SmallVector<NodeRef, 16> IDom;           // idom(N), indexed by number.
  unsigned NumPasses = 0;
};

/// Analysis pass: dominators of a function's CFG by iterative dataflow.
/// Other passes get the result with
/// `FAM.getResult<IterativeDominatorsAnalysis>(F)`.
class IterativeDominatorsAnalysis
    : public llvm::AnalysisInfoMixin<IterativeDominatorsAnalysis> {
  friend llvm::AnalysisInfoMixin<IterativeDominatorsAnalysis>;
  static llvm::AnalysisKey Key;

public:
  using Result = IterativeDominators<llvm::Function *>;
  Result run(llvm::Function &F, llvm::FunctionAnalysisManager &FAM);
};

/// Printer pass for IterativeDominatorsAnalysis, run with
/// `opt -passes='print<dom-iterative>'`.
class IterativeDominatorsPrinterPass
    : public llvm::RequiredPassInfoMixin<IterativeDominatorsPrinterPass> {
  llvm::raw_ostream &OS;

public:
  explicit IterativeDominatorsPrinterPass(llvm::raw_ostream &OS) : OS(OS) {}
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_FOUNDATIONS_ANALYSIS_DOMINATORSITERATIVE_H
