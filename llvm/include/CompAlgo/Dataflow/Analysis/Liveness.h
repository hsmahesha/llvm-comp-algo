//===- Liveness.h - Live SSA values by backward dataflow --------*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Liveness: which values may still be read later. The first client of the
// dataflow framework (DataflowFramework.h), and the simplest: a backward
// "may" problem.
//
// 1. WHAT IS LIVENESS?
// --------------------
// A value v is *live* at a program point if some path from that point
// reaches a use of v without passing through v's definition again. "Some
// path" makes it a may problem: v must be kept if it MIGHT be read.
//
//   * v is live-in at B if it is live at the start of B,
//   * v is live-out at B if it is live at the end of B.
//
// In SSA every value has one definition, so "without passing its
// definition again" only matters around loops; the definition dominates
// every use, so a live value is always one that has been computed.
//
// 2. WHY COMPILERS CARE
// ---------------------
//   * Register allocation: two values that are live at the same point
//     *interfere* and need different registers. Liveness is its first step.
//   * Pruned SSA (layer 0, SSAConstruction.h): a phi for v is only needed
//     where v is live-in. Layer 0 computed that for one variable at a time;
//     here it is computed for all values at once.
//   * Dead stores: a store to a variable that is not live after it is
//     useless (on memory, this needs the non-SSA view of the next lesson,
//     reaching definitions).
//   * Debugging: a value that is not live can no longer be shown in a
//     debugger after optimization ("<optimized out>").
//
// 3. LIVENESS AS A DATAFLOW PROBLEM
// ---------------------------------
// Liveness flows backward: whether v is live at the end of B depends on
// what B's successors do. In the framework's terms:
//
//   facts      one bit per SSA value (function arguments and instructions
//              that produce a value)
//   direction  backward
//   meet       union (may)
//   Gen(B)     the values B reads before defining them: its *upward-
//              exposed uses* (UEVar in Engineering a Compiler)
//   Kill(B)    the values B defines (VarKill)
//   boundary   empty: nothing is live after the function returns
//
//   Out(B) = ∪ In(S) over the successors S of B
//   In(B)  = Gen(B) ∪ (Out(B) − Kill(B))
//
// The worklist visits blocks in postorder, so successors usually come
// first.
//
// 4. PHIS: USES ON EDGES
// ----------------------
// A phi does not read its operands in its own block. In
//
//   join:
//     %x = phi i32 [ %a, %left ], [ %b, %right ]
//
// %a is read only on the edge left -> join, and %b only on right -> join
// (the same rule as layer 0's DefUse.h and SSADominance.h). So:
//
//   * a phi operand is live-out of its incoming block, through the
//     framework's EdgeGen(left, join) = {%a} and EdgeGen(right, join) =
//     {%b}, and NOT live-in at join: %a is not live on the path through
//     right;
//   * a phi result is defined at the very start of its block: it is in
//     Kill(join), and is not live-in at join.
//
// This is the convention LLVM's register allocator uses too, where phis
// become copies at the end of each incoming block.
//
// 5. WORKED EXAMPLE
// -----------------
//   define i32 @worked_example(i32 %n) {
//   entry:
//     br label %loop
//   loop:
//     %i   = phi i32 [ 0, %entry ], [ %i.next, %body ]
//     %sum = phi i32 [ 0, %entry ], [ %sum.next, %body ]
//     %cmp = icmp slt i32 %i, %n
//     br i1 %cmp, label %body, label %exit
//   body:
//     %sum.next = add i32 %sum, %i
//     %i.next   = add i32 %i, 1
//     br label %loop
//   exit:
//     ret i32 %sum
//   }
//
// Local sets, and the edge sets of the phis:
//
//   block   Gen          Kill
//   entry   {}           {}
//   loop    {%n}         {%i, %sum, %cmp}    (%i is read after its phi)
//   body    {%sum, %i}   {%sum.next, %i.next}
//   exit    {%sum}       {}
//
//   EdgeGen(body, loop) = {%i.next, %sum.next}   (constants are not values)
//
// Solving (exit has no successors, so Out(exit) is the empty boundary):
//
//   block   In                Out
//   entry   {%n}              {%n}
//   loop    {%n}              {%n, %i, %sum}
//   body    {%n, %i, %sum}    {%n, %sum.next, %i.next}
//   exit    {%sum}            {}
//
// Things to notice:
//   * %n is live everywhere in the loop: every iteration reads it.
//   * %sum is live-out at loop but not live-in: the phi defines it at the
//     top of loop.
//   * %i.next is live-out at body only, carried by the back edge to its
//     phi; it is never live-in anywhere.
//   * %cmp is used only in its own block, so it is never live-in or
//     live-out: a register allocator can reuse its register right away.
//
// 6. ANOTHER WAY: ONE VALUE AT A TIME
// -----------------------------------
// The dataflow solver computes all values together, a block at a time. The
// other classic method takes one value at a time: start from each use and
// walk the CFG backward until the definition is reached, marking every
// block passed as live-in. That is the method of layer 0's pruned SSA, and
// for SSA it is often faster, as each value is live in only a few blocks.
// Liveness.cpp runs it as a self-check in builds with assertions enabled.
//
// LLVM has no general IR-level liveness analysis: IR passes ask simpler
// questions through use lists ("is v used outside its block?"). The
// register allocator computes liveness on machine IR (LiveVariables,
// LiveIntervals).
//
// 7. LIMITATIONS
// --------------
//   * Only SSA values. Memory (allocas read by loads and written by
//     stores) is not tracked; reaching definitions handles such variables.
//   * Facts at block boundaries only. Liveness before each instruction is
//     found by walking the block backward from Out(B): remove what an
//     instruction defines, add what it reads.
//   * Unreachable blocks are included: a value used there is live in them
//     and may make the blocks that jump to them look live too.
//
// References:
//   * K. Cooper, L. Torczon. Engineering a Compiler, 2nd ed., chapter
//     8.6.1 (live variables) and 9.2.2.
//   * F. Rastello, F. Bouchez Tichadou (eds.). SSA-based Compiler Design.
//     Springer, 2022, the chapter on liveness (both methods, for SSA).
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_DATAFLOW_ANALYSIS_LIVENESS_H
#define COMPALGO_DATAFLOW_ANALYSIS_LIVENESS_H

#include "CompAlgo/Dataflow/Analysis/DataflowFramework.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/PassManager.h"

namespace llvm {
class BasicBlock;
class Function;
class Value;
class raw_ostream;
} // namespace llvm

namespace compalgo {

/// The live-in and live-out values of every block of a function.
class Liveness {
public:
  explicit Liveness(llvm::Function &F);

  /// The values tracked, numbered by position: the arguments, then each
  /// instruction that produces a value, in block order.
  llvm::ArrayRef<llvm::Value *> values() const { return Values; }

  bool isLiveIn(const llvm::Value *V, const llvm::BasicBlock *BB) const;
  bool isLiveOut(const llvm::Value *V, const llvm::BasicBlock *BB) const;

  /// Live-in or live-out values of \p BB, in the order of values().
  llvm::SmallVector<llvm::Value *, 8> liveIn(const llvm::BasicBlock *BB) const;
  llvm::SmallVector<llvm::Value *, 8> liveOut(const llvm::BasicBlock *BB) const;

private:
  llvm::SmallVector<llvm::Value *, 32> Values;
  llvm::DenseMap<const llvm::Value *, unsigned> Index;
  DataflowResult Result;
};

/// Computes liveness with the dataflow framework. In builds with assertions
/// enabled, checks it against the one-value-at-a-time method (section 6).
class LivenessAnalysis : public llvm::AnalysisInfoMixin<LivenessAnalysis> {
  friend llvm::AnalysisInfoMixin<LivenessAnalysis>;
  static llvm::AnalysisKey Key;

public:
  using Result = Liveness;
  Result run(llvm::Function &F, llvm::FunctionAnalysisManager &FAM);
};

/// Prints live-in and live-out per block: `opt -passes='print<liveness>'`.
class LivenessPrinterPass
    : public llvm::OptionalPassInfoMixin<LivenessPrinterPass> {
  llvm::raw_ostream &OS;

public:
  explicit LivenessPrinterPass(llvm::raw_ostream &OS) : OS(OS) {}
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_DATAFLOW_ANALYSIS_LIVENESS_H
