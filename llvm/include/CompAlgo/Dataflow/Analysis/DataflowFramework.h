//===- DataflowFramework.h - Gen/kill bitvector dataflow solver -*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// A dataflow framework: one solver shared by many analyses. Liveness,
// reaching definitions, available expressions and very busy expressions
// (this layer) are each a short client of it: they say what their facts are and what each block
// does to them, and the solver does the rest.
//
// Layer 0 already solved one dataflow problem by hand: dominators
// (DominatorsIterative.h), with a round-robin loop written just for them.
// Liveness in SSA construction (SSAConstruction.h) was a second one, for
// one variable at a time. This lesson pulls out what such problems have in
// common.
//
// 1. WHAT IS A DATAFLOW PROBLEM?
// ------------------------------
// A dataflow analysis computes a set of *facts* at every point of the
// program, e.g. "the value of x computed here may still be read later"
// (liveness) or "a + b has already been computed on every path to here"
// (available expressions). Facts are computed per basic block:
//
//   In(B)  = the facts that hold at the start of B,
//   Out(B) = the facts that hold at the end of B.
//
// Two kinds of equations link them:
//
//   * Transfer: what B itself does to the facts. Most classic problems
//     use the gen/kill form:
//
//       Out(B) = Gen(B) ∪ (In(B) − Kill(B))      (forward problems)
//
//     Kill(B) are the facts B destroys (x is overwritten, so the old
//     value of x is no longer of interest), Gen(B) the facts B creates.
//     Gen and Kill are *local*: computed once by looking at B alone.
//
//   * Meet: how facts from several neighbours combine at a join.
//
//       In(B) = meet of Out(P) over the predecessors P of B
//
// A *backward* problem runs against the flow of control: facts flow from
// the successors of B to B, so the two sets swap roles:
//
//       Out(B) = meet of In(S) over the successors S of B
//       In(B)  = Gen(B) ∪ (Out(B) − Kill(B))
//
// The solver below handles both. It calls the set on the side facts come
// from the *input* (In for forward, Out for backward), and the other one
// the *output*.
//
// 2. MAY AND MUST: THE FOUR CLASSIC PROBLEMS
// ------------------------------------------
// The meet is union or intersection:
//
//   * Union, a *may* problem: a fact holds if it holds along SOME path.
//     "x may be read later" is enough to keep x in a register.
//   * Intersection, a *must* problem: a fact holds only if it holds along
//     EVERY path. "a + b is available" must be true however we got here,
//     or reusing it would read garbage.
//
// Direction times meet gives the four textbook problems:
//
//                 forward                   backward
//     may (∪)     reaching definitions      liveness
//     must (∩)    available expressions     very busy expressions
//
// Dominators fit too: forward, must, Gen(B) = {B}, Kill(B) = {}. The
// equation of DominatorsIterative.h is exactly this framework's.
//
// 3. BOUNDARY AND INITIAL VALUES, AND WHY "MUST" STARTS FULL
// ----------------------------------------------------------
// Where the flow starts, there are no neighbours to meet over, so the
// client gives a *boundary* value: In(entry) for a forward problem, Out of
// every exit block (a block with no successors: ret, unreachable) for a
// backward one. Usually it is empty: nothing is available before the
// function starts, nothing is live after it returns.
//
// Every other block needs a starting guess, and loops make the guess
// matter. Take available expressions on a loop:
//
//   entry:  t = a + b
//   header: ...          (a, b not changed in the loop)
//   latch:  br header
//
// In(header) = Out(entry) ∩ Out(latch), and Out(latch) depends on
// In(header) in a circle. Starting Out(latch) EMPTY gives In(header) = {}:
// "a + b is not available", which is safe but needlessly pessimistic; the
// circle never gets the chance to show the opposite. Starting it FULL
// ("everything is available until shown otherwise") gives the right
// answer, {a + b}: each round only removes facts that some path disproves.
//
// So the initial guess is the *identity of the meet*: the empty set for
// union (∪ {} changes nothing), the full set for intersection (∩ all
// changes nothing). It is also what the meet over zero neighbours gives, so
// a block with no predecessors (unreachable code, forward) or no path to
// an exit (an infinite loop, backward) just keeps it.
//
// In lattice terms: the possible values of a set form a *lattice* ordered
// by ⊆, the meet is its join or meet operation, and the solver finds the
// *maximal fixed point* (MFP): the best solution of the equations that is
// still safe. For gen/kill problems, MFP is also the *meet-over-all-paths*
// solution (MOP), the ideal answer that looks at every path separately:
// gen/kill transfer functions are distributive, f(a ∪ b) = f(a) ∪ f(b), so
// meeting early loses nothing.
//
// 4. THE SOLVER: A WORKLIST
// -------------------------
//   put every block on the worklist
//   while the worklist is not empty:
//     take a block B
//     input(B)  = boundary, or the meet over B's neighbours on the input side
//     output(B) = Gen(B) ∪ (input(B) − Kill(B))
//     if output(B) changed: put B's neighbours on the output side back on
//                           the worklist (their input depends on it)
//
// Compared with layer 0's round-robin ("sweep all blocks until a sweep
// changes nothing"), only blocks whose input may have changed are
// revisited.
//
// Why it ends: the transfer and the meet are *monotone*: a bigger input
// never gives a smaller output. Starting from the identity, each set can
// then only move one way (grow for union, shrink for intersection), and it
// has only NumFacts bits to change. Each change of output(B) puts at most
// a few blocks back, so the total work is bounded.
//
// Why order matters for speed, not for the answer: any order reaches the
// same fixed point, but a good one gets there in fewer visits. A forward
// problem visits blocks in reverse postorder (layer 0's DFSOrder), so that
// in loop-free code every predecessor comes before its successors and one
// visit each is enough; only back edges cause revisits. A backward problem
// uses postorder, which puts successors first. (Strictly, the best order
// for a backward problem is the reverse postorder of the *reverse* CFG;
// postorder is the usual cheap approximation, and differs only in where
// the walk starts.)
//
// 5. FACTS ON EDGES, FOR SSA PHIS
// -------------------------------
// A phi reads each operand on an incoming *edge*, not in its own block:
// `%x = phi [%a, %left], [%b, %right]` reads %a only when coming from
// %left. No block-level Gen can say that: putting %a in Gen(%join) would
// claim %a is read on the edge from %right too.
//
// So a client may also give EdgeGen(P, S): facts created on the edge
// P -> S itself. The value sent along an edge becomes
//
//   output(neighbour) ∪ EdgeGen(edge)
//
// before the meet. Liveness (Liveness.h) uses it for phi operands; the
// other problems leave it empty.
//
// 6. LIMITATIONS
// --------------
//   * Facts are bits and blocks transform them by gen/kill only. That fits
//     problems where each fact is created or destroyed regardless of the
//     others. Constant propagation does not fit: whether `x = y + z` is
//     constant depends on what y and z are, and the lattice of a value is
//     not a set of bits. SCCP (later in this layer) uses its own solver.
//   * Facts are computed only at block boundaries. A client that needs
//     them before each instruction walks the block itself, starting from
//     In (forward) or Out (backward).
//   * One function at a time: calls are not followed (intraprocedural).
//   * Unreachable blocks are solved too, with whatever their neighbours
//     give. No reachability is assumed.
//
// References:
//   * A. Aho, M. Lam, R. Sethi, J. Ullman. Compilers: Principles,
//     Techniques, and Tools, 2nd ed., chapter 9.2-9.3.
//   * K. Cooper, L. Torczon. Engineering a Compiler, 2nd ed., chapter 9.2.
//   * G. Kildall. A Unified Approach to Global Program Optimization.
//     POPL 1973. (The original lattice framework.)
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_DATAFLOW_ANALYSIS_DATAFLOWFRAMEWORK_H
#define COMPALGO_DATAFLOW_ANALYSIS_DATAFLOWFRAMEWORK_H

#include "llvm/ADT/BitVector.h"
#include "llvm/ADT/DenseMap.h"
#include <utility>

namespace llvm {
class BasicBlock;
class Function;
} // namespace llvm

namespace compalgo {

/// Forward: facts flow from predecessors. Backward: from successors.
enum class DataflowDirection { Forward, Backward };

/// Union: a "may" problem. Intersection: a "must" problem (section 2).
enum class MeetOperator { Union, Intersection };

/// A gen/kill problem over the CFG of one function, as the client
/// describes it. Facts are numbered 0 .. NumFacts-1; what they mean is up
/// to the client.
struct DataflowProblem {
  DataflowDirection Direction = DataflowDirection::Forward;
  MeetOperator Meet = MeetOperator::Union;
  unsigned NumFacts = 0;

  /// In(entry) for a forward problem; Out(B) of every block with no
  /// successors for a backward one (section 3). NumFacts bits.
  llvm::BitVector Boundary;

  /// Gen(B) and Kill(B), NumFacts bits each, for every block of the
  /// function.
  llvm::DenseMap<const llvm::BasicBlock *, llvm::BitVector> Gen;
  llvm::DenseMap<const llvm::BasicBlock *, llvm::BitVector> Kill;

  /// Facts created on the edge (From, To) itself (section 5). Usually
  /// empty; edges not listed create nothing.
  using Edge = std::pair<const llvm::BasicBlock *, const llvm::BasicBlock *>;
  llvm::DenseMap<Edge, llvm::BitVector> EdgeGen;
};

/// The solution: the facts at the start and end of every block.
struct DataflowResult {
  llvm::DenseMap<const llvm::BasicBlock *, llvm::BitVector> In;
  llvm::DenseMap<const llvm::BasicBlock *, llvm::BitVector> Out;
};

/// Solves \p P on the CFG of \p F with the worklist of section 4.
DataflowResult solveDataflow(llvm::Function &F, const DataflowProblem &P);

} // namespace compalgo

#endif // COMPALGO_DATAFLOW_ANALYSIS_DATAFLOWFRAMEWORK_H
