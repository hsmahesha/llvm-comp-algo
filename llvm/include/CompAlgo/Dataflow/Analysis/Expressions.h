//===- Expressions.h - Numbered expressions of a function -------*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The expressions of a function, numbered e0, e1, ...: the facts of
// available expressions (AvailableExprs.h) and very busy expressions
// (VeryBusyExprs.h). What counts as an expression, and when two are the
// same, is explained in AvailableExprs.h, section 4. In short:
//
//   * binary operators, compares and casts, identified by opcode,
//     predicate, result type and operand values, in order;
//   * loads of variables (promotable allocas, SSAConstruction.h), which a
//     store to the variable makes stale.
//
// This is a helper with no pass of its own.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_DATAFLOW_ANALYSIS_EXPRESSIONS_H
#define COMPALGO_DATAFLOW_ANALYSIS_EXPRESSIONS_H

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"

namespace llvm {
class AllocaInst;
class Function;
class Instruction;
class raw_ostream;
} // namespace llvm

namespace compalgo {

class ExpressionTable {
public:
  explicit ExpressionTable(llvm::Function &F);

  /// For each expression, the first instruction that computes it, in
  /// function order.
  llvm::ArrayRef<llvm::Instruction *> expressions() const { return Exprs; }

  /// The number of the expression \p I computes, or -1 if \p I is not an
  /// expression.
  int numberOf(const llvm::Instruction *I) const;

  /// If \p I is a store to a variable that is loaded somewhere, the number
  /// of that load expression, which the store kills; otherwise -1.
  int killedByStore(const llvm::Instruction *I) const;

  /// Prints expression \p E: "add %a, %b", "icmp slt %i, %n",
  /// "zext %a to i64", "load %x".
  void print(llvm::raw_ostream &OS, unsigned E) const;

private:
  llvm::SmallVector<llvm::Instruction *, 16> Exprs;
  llvm::DenseMap<const llvm::Instruction *, unsigned> Numbers;
  llvm::DenseMap<const llvm::AllocaInst *, unsigned> LoadExprOf;
};

} // namespace compalgo

#endif // COMPALGO_DATAFLOW_ANALYSIS_EXPRESSIONS_H
