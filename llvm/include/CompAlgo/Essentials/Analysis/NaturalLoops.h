//===- NaturalLoops.h - Natural loops and the loop nest ---------*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Natural loops: finding the loops of a CFG, how they nest, and where they
// are entered and left. Also: telling apart CFGs whose cycles are all
// proper loops (reducible) from those that are not (irreducible).
//
// This is the first lesson of layer 1. It builds on two from layer 0: the
// back edges found by depth-first search (EdgeClassification.h) and the
// dominator tree (DomTree.h).
//
// 1. WHAT IS A LOOP IN A CFG?
// ---------------------------
// Source code has `for` and `while`, but the CFG only has blocks and edges.
// A loop has to be recognized from the shape of the graph. The classic
// definition uses dominance:
//
//   * A *back edge* is an edge T -> H whose target H dominates its source T.
//     H is the loop *header*, T a *latch*.
//   * The *natural loop* of the back edge is H plus every block that can
//     reach T without going through H.
//
// Because H dominates every block of the loop, the header is the only way
// into the loop: every path from the entry into the loop goes through H
// first. That single entry is what makes a loop easy to optimize: code put
// just before H runs once before the loop starts, whichever way the loop
// is reached.
//
// Several back edges can share a header, e.g. a `while` loop whose body
// has a `continue`: one latch at the end of the body, one at the
// `continue`. Their natural loops are merged into one loop with several
// latches.
//
// Other names, all used below:
//   * exit block:  a block outside the loop with a predecessor inside it.
//   * preheader:   the only predecessor of the header from outside the loop,
//                  if it has the header as its only successor. Code hoisted
//                  out of the loop goes there (LICM, layer 3).
//
// 2. WHY COMPILERS CARE
// ---------------------
// Programs spend most of their time in loops, so loops are where
// optimization pays: loop-invariant code motion (LICM), unrolling,
// vectorization, induction variable and strength reduction all work on one
// loop at a time. Register allocators and block placement weigh code by
// loop depth. LLVM gives every loop pass the loop nest from LoopInfo, our
// counterpart of which is this analysis.
//
// 3. THE ALGORITHM
// ----------------
//   1. Find the back edges. Every back edge is a *retreating* edge of a DFS:
//      an edge that DFS classifies as "back" because it goes to an
//      ancestor in the DFS tree (EdgeClassification.h). The reason: a
//      header that dominates a latch is on every path to it, including the
//      DFS tree path, so it is an ancestor. So: take the retreating edges
//      T -> H, and keep those where H dominates T (DomTree.h, O(1)).
//   2. For each header H, find the loop body by walking *backward* from
//      its latches: start with the set {H}, push the latches on a worklist;
//      pop a block B, and if it is not yet in the set, add it and push its
//      predecessors. H is already in the set, so the walk stops there.
//      Unreachable predecessors are skipped: they are in no loop.
//   3. Nesting. Two natural loops with different headers are either
//      disjoint or one is inside the other. A loop's parent is the
//      innermost other loop containing its header. Visiting headers in
//      reverse postorder visits outer loops first (an outer header
//      dominates its inner headers, so it comes earlier in RPO), so the
//      parent of a loop is the last loop already seen that contains its
//      header. Depth: 1 for an outermost loop, parent's depth + 1 otherwise.
//   4. Exits and preheader, by looking at the edges leaving the loop and
//      entering its header.
//
// Cost: step 1 is one DFS, O(blocks + edges). Step 2 is O(edges) per loop,
// so O(edges * loops) in total in the worst case (deeply nested loops
// revisit their inner blocks); fine in practice.
//
// 4. REDUCIBLE AND IRREDUCIBLE CFGs
// ---------------------------------
// In a CFG built from if/else, while, for, break and continue, every cycle
// is a natural loop: the retreating edges are exactly the back edges. Such
// a CFG is *reducible*. A cycle with two entries breaks this:
//
//   entry: br i1 %c, label %a, label %b
//   a:     br i1 %c, label %b, label %exit
//   b:     br label %a
//
// a and b form a cycle, entered at a (from entry) and at b (from entry).
// DFS from entry reaches a first, then b, and sees b -> a as retreating.
// But a does not dominate b (entry -> b avoids a), so b -> a is not a back
// edge, and the cycle is no natural loop. Such a CFG is *irreducible*.
//
// The test: a CFG is reducible if and only if every retreating edge is a
// back edge. This analysis reports the retreating edges that are not.
// (Which edges of an irreducible cycle DFS reports depends on the order it
// visits successors; whether there are any does not.)
//
// Irreducible CFGs come from `goto`, from some compiler transformations,
// and from state machines. Loop passes ignore such cycles, as here; a
// compiler can make the CFG reducible by duplicating code ("node
// splitting"). LLVM's CycleInfo describes them when needed.
//
// 5. WORKED EXAMPLE
// -----------------
// A loop with an inner loop that is a single block:
//
//   entry: br label %outer
//   outer: br i1 %c1, label %inner, label %exit
//   inner: br i1 %c2, label %inner, label %latch
//   latch: br label %outer
//   exit:  ret void
//
// Step 1. DFS: entry, outer, inner (inner -> inner is retreating: a
// self-loop), latch (latch -> outer is retreating), exit.
//   inner -> inner: inner dominates inner.        Back edge, header inner.
//   latch -> outer: outer dominates latch.        Back edge, header outer.
//
// Step 2, header outer: set {outer}, worklist [latch].
//   pop latch: add; push its predecessor inner.
//   pop inner: add; push its predecessors outer (in the set) and inner.
//   pop outer: already in the set.  pop inner: already in the set.
//   Body: {outer, inner, latch}.
// Header inner: set {inner}, worklist [inner]: already in the set.
//   Body: {inner}.
//
// Step 3, in RPO: outer first, depth 1. inner is in outer's body, so its
// parent is outer, depth 2.
//
// Step 4:
//   outer: exits {exit}; preheader entry (outside, only successor outer).
//   inner: exits {latch}; outer is the only predecessor from outside, but
//          it also jumps to exit, so inner has no preheader. Code hoisted
//          out of inner would run even when control goes to exit. A pass
//          that needs a preheader first adds a block on the edge
//          outer -> inner (it is a critical edge: CriticalEdgeSplitting.h).
//
// 6. INTERVIEW NOTES
// ------------------
// Key facts:
//   * Back edge: T -> H with H dominating T. Natural loop: H plus all
//     blocks reaching T without passing H. The header is the single entry.
//   * Back edges sharing a header form one loop with several latches.
//   * Loops with different headers are disjoint or nested.
//   * Reducible: every retreating DFS edge is a back edge. Irreducible
//     cycles have more than one entry and are not natural loops.
//   * Preheader, latch, exit block: the vocabulary of every loop pass.
//
// Questions you may be asked:
//   * "Find the loops in this CFG." Dominators, then back edges, then the
//     backward walk (sections 3 and 5).
//   * "Why use dominance and not just DFS back edges?" A DFS back edge
//     only shows a cycle. Dominance shows it has a single entry, which is
//     what optimizations rely on; without it the cycle is irreducible.
//   * "What is an irreducible loop? How do you handle it?" Section 4.
//   * "Why do loop passes want a preheader?" A single place, outside the
//     loop, that runs exactly once before it, to put hoisted code.
//   * "Why walk backward from the latch, not forward from the header?"
//     Forward from the header also reaches code after the loop; the loop
//     is exactly what can get back to the latch.
//
// Common mistakes:
//   * Treating every DFS back edge as a loop (wrong for irreducible CFGs).
//   * Walking past the header during the backward walk (forgetting to put
//     it in the set first), which pulls in code before the loop.
//   * Making two loops out of two back edges to the same header.
//   * Including unreachable predecessors in the loop body.
//
// REFERENCES
// ----------
//   * Aho, Lam, Sethi, Ullman. "Compilers: Principles, Techniques, and
//     Tools", 2nd ed., section 9.6 (loops in flow graphs, reducibility).
//   * Cooper, Torczon. "Engineering a Compiler", chapter on loops and
//     dominance.
//   * LLVM: llvm/include/llvm/Analysis/LoopInfo.h and the "LLVM Loop
//     Terminology" document (docs/LoopTerminology.rst).
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_ESSENTIALS_ANALYSIS_NATURALLOOPS_H
#define COMPALGO_ESSENTIALS_ANALYSIS_NATURALLOOPS_H

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/PassManager.h"

namespace llvm {
class BasicBlock;
class Function;
class raw_ostream;
} // namespace llvm

namespace compalgo {

template <class NodeRef> class DomTree;

/// One natural loop (section 1).
struct NaturalLoop {
  llvm::BasicBlock *Header = nullptr;
  /// The sources of the back edges to the header.
  llvm::SmallVector<llvm::BasicBlock *, 2> Latches;
  /// All blocks of the loop, in reverse postorder; the header comes first.
  llvm::SmallVector<llvm::BasicBlock *, 8> Blocks;
  /// The exit blocks, in reverse postorder.
  llvm::SmallVector<llvm::BasicBlock *, 2> Exits;
  /// Null if the loop has none (section 1).
  llvm::BasicBlock *Preheader = nullptr;
  /// The index of the enclosing loop in NaturalLoops::loops(), or -1.
  int Parent = -1;
  /// 1 for an outermost loop.
  unsigned Depth = 1;

  bool contains(const llvm::BasicBlock *BB) const {
    return BlockSet.contains(BB);
  }

private:
  friend class NaturalLoops;
  llvm::SmallPtrSet<const llvm::BasicBlock *, 8> BlockSet;
};

/// The natural loops of a function and the irreducible edges (section 4).
class NaturalLoops {
public:
  /// A retreating edge whose target does not dominate its source.
  struct Edge {
    llvm::BasicBlock *From;
    llvm::BasicBlock *To;
  };

  /// \p RetreatingEdges are the edges DFS classified as back edges, in
  /// edge-classification order.
  NaturalLoops(llvm::ArrayRef<Edge> RetreatingEdges,
               const DomTree<llvm::BasicBlock *> &DT);

  /// All loops, headers in reverse postorder: outer loops before the loops
  /// inside them.
  llvm::ArrayRef<NaturalLoop> loops() const { return Loops; }

  /// The innermost loop containing \p BB, or null.
  const NaturalLoop *getLoopFor(const llvm::BasicBlock *BB) const;

  /// The retreating edges that are not back edges. Empty iff the CFG is
  /// reducible.
  llvm::ArrayRef<Edge> irreducibleEdges() const { return IrreducibleEdges; }

private:
  llvm::SmallVector<NaturalLoop, 4> Loops;
  llvm::SmallVector<Edge, 2> IrreducibleEdges;
  llvm::DenseMap<const llvm::BasicBlock *, unsigned> InnermostLoop;
};

/// Finds the natural loops of a function from EdgeClassificationAnalysis and
/// DomTreeAnalysis. In builds with assertions enabled, checks them against
/// llvm::LoopInfo.
class NaturalLoopsAnalysis
    : public llvm::AnalysisInfoMixin<NaturalLoopsAnalysis> {
  friend llvm::AnalysisInfoMixin<NaturalLoopsAnalysis>;
  static llvm::AnalysisKey Key;

public:
  using Result = NaturalLoops;
  Result run(llvm::Function &F, llvm::FunctionAnalysisManager &FAM);
};

/// Prints the loops: `opt -passes='print<natural-loops>'`.
class NaturalLoopsPrinterPass
    : public llvm::OptionalPassInfoMixin<NaturalLoopsPrinterPass> {
  llvm::raw_ostream &OS;

public:
  explicit NaturalLoopsPrinterPass(llvm::raw_ostream &OS) : OS(OS) {}
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_ESSENTIALS_ANALYSIS_NATURALLOOPS_H
