//===- AvailableExprs.h - Available expressions, on SSA ---------*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Available expressions: which computations have already been done, on
// every path, and can be reused instead of redone. The third client of the
// dataflow framework (DataflowFramework.h), and the first "must" problem:
// the meet is intersection, and sets start full.
//
// This lesson runs on SSA, which changes the textbook version in
// interesting ways. Section 3 lists every difference and why.
//
// 1. WHAT IS AN AVAILABLE EXPRESSION?
// -----------------------------------
// An expression `a + b` is *available* at a point p if EVERY path from the
// entry to p computes `a + b`, and neither a nor b changes between that
// computation and p. "Every path" makes it a must problem: reusing a value
// that some path never computed would read garbage.
//
// An instruction whose expression is available where it runs is *fully
// redundant*: its result is already sitting in some register on every
// path. Deleting it, and using the earlier result, is common subexpression
// elimination (CSE).
//
// 2. WHY COMPILERS CARE
// ---------------------
//   * Global CSE: delete fully redundant computations.
//   * Redundant load elimination: a load from a variable that was already
//     loaded, with no store since, can reuse the first load's value.
//   * It is the base of partial redundancy elimination (PRE), which also
//     handles expressions available on only SOME paths, by inserting
//     computations on the others.
//
// 3. THE TEXTBOOK VERSION, AND WHAT CHANGES ON SSA
// ------------------------------------------------
// The textbook works on variables that can be reassigned:
//
//   textbook                          this lesson (SSA)
//   --------                          -----------------
//   expression = text, "a + b"        expression = opcode + operands, where
//                                     operands are SSA values (section 4)
//   x = ... kills every expression    an SSA value is never reassigned, so
//     that reads x                    arithmetic is NEVER killed
//   Kill(B) = expressions using a     Kill(B) = loads of a variable that B
//     variable B assigns                stores to (the only "reassignment"
//                                       left in SSA form is memory)
//
// Why "never killed" is safe. In the textbook, `a + b` computed in one
// loop iteration must not be reused in the next if a changed. In SSA, a
// changes only by being a different value (a phi), and the definition of
// an SSA value dominates every instruction that reads it. So every path
// to p passes the definition of a before any computation of `a + b`, and
// the computation on that path that makes the expression available is
// always one made AFTER the latest definition of a. No kill is needed;
// dominance does its job.
//
// Why loads keep a kill. Memory is not in SSA form: `load %x` reads
// whatever was stored last. So loads of a variable (a promotable alloca,
// as in ReachingDefs.h) are expressions too, and a store to the variable
// kills them: the textbook kill, now on memory.
//
// Why we do not run the textbook version on clang -O0 output. There, every
// source-level `a + b` becomes
//
//   %1 = load i32, ptr %a
//   %2 = load i32, ptr %b
//   %3 = add i32 %1, %2
//
// with fresh loads each time, so two `a + b` never have the same operands.
// Seeing that %1 and a later load of %a hold the same value is *value
// numbering* (layer 3). On SSA the operands are the values themselves, so
// equal expressions look equal.
//
// What SSA does not change: the dataflow equations, intersection as the
// meet, starting full, and the answer for loads.
//
// 4. WHAT COUNTS AS AN EXPRESSION
// -------------------------------
// Instructions that compute a value from their operands only, with no
// side effects, plus loads of variables:
//
//   binary operators   add, mul, sub, and, shl, udiv, ...
//   compares           icmp, fcmp (with the predicate: slt and sgt differ)
//   casts              zext, trunc, sitofp, ... (with the result type)
//   loads              of promotable allocas only (escaping memory could
//                      change behind our back)
//
// Two instructions are the same expression if they have the same opcode,
// predicate, result type and operand values, in the same order.
//
// (A udiv may trap on division by zero, but reusing an EARLIER udiv is
// still safe: if it trapped, we never got here.)
//
// 5. AVAILABLE EXPRESSIONS AS A DATAFLOW PROBLEM
// ----------------------------------------------
//   facts      one bit per expression (e0, e1, ...), numbered in the order
//              they first appear in the function
//   direction  forward
//   meet       intersection (must)
//   Gen(B)     expressions B computes and does not kill afterwards
//   Kill(B)    loads of every variable B stores to
//   boundary   In(entry) = {}: nothing is computed before the function
//   start      every other set FULL (DataflowFramework.h, section 3)
//
//   In(B)  = ∩ Out(P) over the predecessors P of B
//   Out(B) = Gen(B) ∪ (In(B) − Kill(B))
//
// Redundant instructions are then found by walking each block forward
// from In(B): an instruction is redundant if its expression is in the
// current set; after it, it is (it was just computed); a store removes the
// loads of its variable.
//
// 6. WORKED EXAMPLE
// -----------------
//   entry:  %x = alloca i32
//           store i32 %a, ptr %x
//           %l0 = load i32, ptr %x       e0: load %x
//           br i1 %c, label %then, label %else
//   then:   %t1 = add i32 %a, %b         e1: add %a, %b
//           br label %join
//   else:   %t2 = add i32 %a, %b         e1
//           %m1 = mul i32 %a, %b         e2: mul %a, %b
//           store i32 %b, ptr %x         kills e0
//           br label %join
//   join:   %t3 = add i32 %a, %b         redundant: e1 on both paths
//           %m2 = mul i32 %a, %b         not redundant: only else has it
//           %l1 = load i32, ptr %x       not redundant: else stored to %x
//
//   block   Gen            Kill    In          Out
//   entry   {e0}           {e0}    {}          {e0}
//   then    {e1}           {}      {e0}        {e0, e1}
//   else    {e1, e2}       {e0}    {e0}        {e1, e2}
//   join    {e0, e1, e2}   {}      {e1}        {e0, e1, e2}
//
// In(join) = {e0, e1} ∩ {e1, e2} = {e1}.
//
// Note that neither %t1 nor %t2 dominates %t3, yet %t3 is redundant.
// Dominator-based CSE (layer 3, GVN) only reuses a computation that
// dominates the new one, so it misses this; available expressions finds
// it. To actually delete %t3, a phi of %t1 and %t2 must be put in join.
//
// 7. LIMITATIONS
// --------------
//   * Operand order matters: `add %a, %b` and `add %b, %a` are different
//     expressions, though add is commutative. So are `add %x, 1` and
//     `add %y, 1` when %x and %y are equal values. Spotting both is value
//     numbering (layer 3).
//   * Fully redundant only: an expression computed on some paths but not
//     all is not available. Removing those partial redundancies is PRE.
//   * A store makes the stored value known (`store %a, ptr %x` then
//     `load %x` is just %a), but `load %x` itself is not available until
//     some load computes it. Store-to-load forwarding is a separate step.
//   * Unreachable blocks: no path reaches them, so "every path computes
//     e" is vacuously true and everything is available there.
//
// References:
//   * A. Aho, M. Lam, R. Sethi, J. Ullman. Compilers: Principles,
//     Techniques, and Tools, 2nd ed., chapter 9.2.6.
//   * K. Cooper, L. Torczon. Engineering a Compiler, 2nd ed., chapter
//     9.2.4 (available expressions) and 10.3 (PRE).
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_DATAFLOW_ANALYSIS_AVAILABLEEXPRS_H
#define COMPALGO_DATAFLOW_ANALYSIS_AVAILABLEEXPRS_H

#include "CompAlgo/Dataflow/Analysis/DataflowFramework.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/PassManager.h"

namespace llvm {
class BasicBlock;
class Function;
class Instruction;
class raw_ostream;
} // namespace llvm

namespace compalgo {

/// The available expressions of a function, and the fully redundant
/// instructions they reveal.
class AvailableExprs {
public:
  explicit AvailableExprs(llvm::Function &F);

  /// The expressions, e0, e1, ...: for each, the first instruction that
  /// computes it, in function order.
  llvm::ArrayRef<llvm::Instruction *> expressions() const { return Exprs; }

  /// The expression number of \p I, or -1 if \p I is not an expression.
  int expressionOf(const llvm::Instruction *I) const;

  /// The expressions available at the start or end of \p BB.
  const llvm::BitVector &availableIn(const llvm::BasicBlock *BB) const {
    return Result.In.at(BB);
  }
  const llvm::BitVector &availableOut(const llvm::BasicBlock *BB) const {
    return Result.Out.at(BB);
  }

  /// The fully redundant instructions, in function order.
  llvm::ArrayRef<llvm::Instruction *> redundant() const { return Redundant; }

private:
  llvm::SmallVector<llvm::Instruction *, 16> Exprs;
  llvm::DenseMap<const llvm::Instruction *, unsigned> ExprOf;
  DataflowResult Result;
  llvm::SmallVector<llvm::Instruction *, 8> Redundant;
};

/// Computes available expressions with the dataflow framework. In builds
/// with assertions enabled, checks them against a walk over the paths.
class AvailableExprsAnalysis
    : public llvm::AnalysisInfoMixin<AvailableExprsAnalysis> {
  friend llvm::AnalysisInfoMixin<AvailableExprsAnalysis>;
  static llvm::AnalysisKey Key;

public:
  using Result = AvailableExprs;
  Result run(llvm::Function &F, llvm::FunctionAnalysisManager &FAM);
};

/// Prints the expressions, the sets per block and the redundant
/// instructions: `opt -passes='print<available-exprs>'`.
class AvailableExprsPrinterPass
    : public llvm::OptionalPassInfoMixin<AvailableExprsPrinterPass> {
  llvm::raw_ostream &OS;

public:
  explicit AvailableExprsPrinterPass(llvm::raw_ostream &OS) : OS(OS) {}
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_DATAFLOW_ANALYSIS_AVAILABLEEXPRS_H
