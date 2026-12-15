//===- VeryBusyExprs.h - Very busy (anticipated) expressions ----*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Very busy expressions: which computations will certainly be done later,
// on every path, before their operands change. The fourth client of the
// dataflow framework (DataflowFramework.h), and the last cell of its table:
// a backward "must" problem.
//
// It is the mirror image of available expressions (AvailableExprs.h):
// available looks back ("already computed on every path to here"), very
// busy looks ahead ("will be computed on every path from here"). The
// expressions are the same, numbered by ExpressionTable (Expressions.h).
//
// 1. WHAT IS A VERY BUSY EXPRESSION?
// ----------------------------------
// An expression e is *very busy* (or *anticipated*) at a point p if EVERY
// path from p to the function's exit computes e, before any of e's
// operands changes. "Every path" makes it a must problem.
//
// If e is very busy at p, computing it at p is safe and never wasted: every
// path would compute it anyway, with the same operands. So all those later
// computations can be replaced by one at p: *code hoisting*. It saves code
// size; on any single path it does the same work, moved earlier.
//
// 2. WHY COMPILERS CARE
// ---------------------
//   * Code hoisting: one computation at a branch instead of one in every
//     arm (section 6).
//   * Partial redundancy elimination (PRE, layer 4): lazy code motion
//     places a computation where it is anticipated (very busy) and not
//     yet available. Anticipation tells where it is SAFE to insert; insertion
//     at a point where the expression is not anticipated could compute it
//     on a path that never needed it, which wastes time or, for a
//     division, can even trap.
//
// 3. AVAILABLE VS VERY BUSY ON SSA: THE KILL COMES BACK
// -----------------------------------------------------
// On SSA, available expressions needed no kill for arithmetic: the
// definition of an operand dominates every computation using it, so
// looking BACK from a use one always meets a computation before the
// definition (AvailableExprs.h, section 3).
//
// Looking AHEAD, dominance does not help. Take
//
//   loop:
//     %i  = phi i32 [ %a, %entry ], [ %i1, %loop ]
//     %i1 = add i32 %i, %b
//
// Every path from the end of %entry computes `add %i, %b` right away. But
// it is not very busy there: %i does not exist yet at the end of %entry,
// and on the next trip %i is a different value. The definition of %i (the
// phi) stands between the point and the computation. So:
//
//   Kill(B) = expressions with an operand that B defines (any instruction,
//             phis included), plus loads of variables B stores to.
//
// That is the textbook kill again ("x = ... kills expressions using x"),
// read in SSA terms: in SSA, an operand "changes" only at its one
// definition. The asymmetry: going forward, a definition is always met
// before its uses and kills nothing new; going backward, it is met after
// them and must stop them.
//
// As in available expressions, loads of variables are killed by stores to
// the variable.
//
// 4. VERY BUSY EXPRESSIONS AS A DATAFLOW PROBLEM
// ----------------------------------------------
//   facts      one bit per expression (e0, e1, ...), as in
//              AvailableExprs.h, section 4
//   direction  backward
//   meet       intersection (must)
//   Gen(B)     expressions B computes before anything in B kills them:
//              its *upward-exposed* expressions
//   Kill(B)    section 3
//   boundary   Out(B) = {} for every exit block: nothing is computed after
//              the function returns
//   start      every other set FULL (DataflowFramework.h, section 3)
//
//   Out(B) = ∩ In(S) over the successors S of B
//   In(B)  = Gen(B) ∪ (Out(B) − Kill(B))
//
// Gen(B) is found by walking B backward: at each instruction, first remove
// the expressions it kills (they cannot be anticipated above it), then add
// the expression it computes.
//
// 5. WHERE TO HOIST
// -----------------
// The printer lists *hoisting opportunities*: a block B with two or more
// successors, and an expression e that is very busy at B's end but not
// computed in B. Computing e at the end of B covers all the computations
// below. It is always legal there: every path from B's end reaches a
// computation of e without passing the definitions of e's operands, and
// those definitions dominate the computation, so they must already
// dominate B's end.
//
// 6. WORKED EXAMPLE
// -----------------
//   entry:  %x = alloca i32
//           store i32 %a, ptr %x
//           br i1 %c, label %then, label %else
//   then:   %t1 = add i32 %a, %b         e0: add %a, %b
//           %l1 = load i32, ptr %x       e1: load %x
//           br label %join
//   else:   store i32 %b, ptr %x         kills e1
//           %t2 = add i32 %a, %b         e0
//           %l2 = load i32, ptr %x       e1
//           %m  = mul i32 %t2, %l2       e2: mul %t2, %l2
//           br label %join
//   join:   %p = phi i32 [ %t1, %then ], [ %m, %else ]
//           ret i32 %p
//
//   block   Gen        Kill        In          Out
//   entry   {}         {e1}        {e0}        {e0}
//   then    {e0, e1}   {}          {e0, e1}    {}
//   else    {e0}       {e1, e2}    {e0}        {}
//   join    {}         {}          {}          {}
//
// (Kill(entry) has e1 because entry defines %x, the operand of load %x,
// and stores to it. Kill(else) has e2 because else defines %t2 and %l2.)
//
// Out(entry) = In(then) ∩ In(else) = {e0, e1} ∩ {e0} = {e0}.
//
// So `add %a, %b` can be hoisted to the end of entry, replacing %t1 and
// %t2. `load %x` cannot: on the else path, %x is stored to first, so a
// load at the end of entry would read the old value.
//
// 7. LIMITATIONS
// --------------
//   * The same expression rules as available expressions: operand order
//     matters, and only fully anticipated expressions count.
//   * Loops: an expression computed in a loop body is not very busy before
//     the loop, because the path that runs the loop zero times skips it.
//     Moving it out of the loop is LICM's job (layer 5), which proves it
//     safe to compute speculatively or guards it.
//   * Paths that never reach an exit (infinite loops) never fail the "every
//     path" test, so everything is very busy inside them.
//
// References:
//   * A. Aho, M. Lam, R. Sethi, J. Ullman. Compilers: Principles,
//     Techniques, and Tools, 2nd ed., chapter 9.5 (anticipated
//     expressions, in lazy code motion).
//   * S. Muchnick. Advanced Compiler Design and Implementation, chapter
//     13.5 (very busy expressions and code hoisting).
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_DATAFLOW_ANALYSIS_VERYBUSYEXPRS_H
#define COMPALGO_DATAFLOW_ANALYSIS_VERYBUSYEXPRS_H

#include "CompAlgo/Dataflow/Analysis/DataflowFramework.h"
#include "CompAlgo/Dataflow/Analysis/Expressions.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/PassManager.h"

namespace llvm {
class BasicBlock;
class Function;
class raw_ostream;
} // namespace llvm

namespace compalgo {

/// The very busy expressions of a function, and where they can be hoisted.
class VeryBusyExprs {
public:
  explicit VeryBusyExprs(llvm::Function &F);

  /// The expressions, e0, e1, ...
  const ExpressionTable &table() const { return Table; }

  /// The expressions very busy at the start or end of \p BB.
  const llvm::BitVector &veryBusyIn(const llvm::BasicBlock *BB) const {
    return Result.In.at(BB);
  }
  const llvm::BitVector &veryBusyOut(const llvm::BasicBlock *BB) const {
    return Result.Out.at(BB);
  }

  /// A hoisting opportunity (section 5): compute expression Expr at the end
  /// of Block.
  struct Hoist {
    llvm::BasicBlock *Block;
    unsigned Expr;
  };
  /// All of them, by block in function order, then by expression.
  llvm::ArrayRef<Hoist> hoists() const { return Hoists; }

private:
  ExpressionTable Table;
  DataflowResult Result;
  llvm::SmallVector<Hoist, 4> Hoists;
};

/// Computes very busy expressions with the dataflow framework. In builds
/// with assertions enabled, checks them against a walk over the paths.
class VeryBusyExprsAnalysis
    : public llvm::AnalysisInfoMixin<VeryBusyExprsAnalysis> {
  friend llvm::AnalysisInfoMixin<VeryBusyExprsAnalysis>;
  static llvm::AnalysisKey Key;

public:
  using Result = VeryBusyExprs;
  Result run(llvm::Function &F, llvm::FunctionAnalysisManager &FAM);
};

/// Prints the expressions, the sets per block and the hoisting
/// opportunities: `opt -passes='print<very-busy-exprs>'`.
class VeryBusyExprsPrinterPass
    : public llvm::OptionalPassInfoMixin<VeryBusyExprsPrinterPass> {
  llvm::raw_ostream &OS;

public:
  explicit VeryBusyExprsPrinterPass(llvm::raw_ostream &OS) : OS(OS) {}
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_DATAFLOW_ANALYSIS_VERYBUSYEXPRS_H
