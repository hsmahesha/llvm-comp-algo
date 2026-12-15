//===- Expressions.cpp - Numbered expressions of a function ---------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Numbers the expressions of a function. See
// include/CompAlgo/Dataflow/Analysis/Expressions.h; "section 4" below is
// section 4 of AvailableExprs.h.
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Dataflow/Analysis/Expressions.h"
#include "CompAlgo/Foundations/Transforms/SSAConstruction.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/InstrTypes.h"
#include "llvm/IR/Instructions.h"
#include "llvm/Support/raw_ostream.h"
#include <map>
#include <tuple>
#include <vector>

using namespace llvm;

namespace compalgo {

/// The variable (promotable alloca) \p I loads from, or null.
static const AllocaInst *loadedVariable(const Instruction *I) {
  auto *LI = dyn_cast<LoadInst>(I);
  auto *AI = LI ? dyn_cast<AllocaInst>(LI->getPointerOperand()) : nullptr;
  return AI && isPromotableAlloca(AI) ? AI : nullptr;
}

/// The variable \p I stores to, or null.
static const AllocaInst *storedVariable(const Instruction *I) {
  auto *SI = dyn_cast<StoreInst>(I);
  auto *AI = SI ? dyn_cast<AllocaInst>(SI->getPointerOperand()) : nullptr;
  return AI && isPromotableAlloca(AI) ? AI : nullptr;
}

/// Section 4: is \p I an expression?
static bool isExpression(const Instruction *I) {
  return isa<BinaryOperator>(I) || isa<CmpInst>(I) || isa<CastInst>(I) ||
         loadedVariable(I);
}

/// Section 4: what makes two expressions the same. Opcode, predicate (0 if
/// not a compare), result type, and the operands in order. A std::map key
/// so that equal expressions find each other.
using ExprKey = std::tuple<unsigned, unsigned, Type *, std::vector<Value *>>;

static ExprKey keyOf(const Instruction *I) {
  unsigned Pred = 0;
  if (auto *Cmp = dyn_cast<CmpInst>(I))
    Pred = Cmp->getPredicate();
  return {I->getOpcode(), Pred, I->getType(),
          std::vector<Value *>(I->op_begin(), I->op_end())};
}

ExpressionTable::ExpressionTable(Function &F) {
  // Number the expressions in the order they first appear; every later
  // instruction with the same key gets the same number.
  std::map<ExprKey, unsigned> ByKey;
  for (BasicBlock &BB : F)
    for (Instruction &I : BB) {
      if (!isExpression(&I))
        continue;
      auto [It, Inserted] = ByKey.insert({keyOf(&I), Exprs.size()});
      if (Inserted)
        Exprs.push_back(&I);
      Numbers[&I] = It->second;
    }

  // The load expression of each variable. A promotable alloca is loaded
  // with one type only, so there is at most one.
  for (unsigned E = 0, N = Exprs.size(); E != N; ++E)
    if (const AllocaInst *Var = loadedVariable(Exprs[E]))
      LoadExprOf[Var] = E;
}

int ExpressionTable::numberOf(const Instruction *I) const {
  auto It = Numbers.find(I);
  return It == Numbers.end() ? -1 : static_cast<int>(It->second);
}

int ExpressionTable::killedByStore(const Instruction *I) const {
  const AllocaInst *Var = storedVariable(I);
  auto It = Var ? LoadExprOf.find(Var) : LoadExprOf.end();
  return It == LoadExprOf.end() ? -1 : static_cast<int>(It->second);
}

void ExpressionTable::print(raw_ostream &OS, unsigned E) const {
  const Instruction *I = Exprs[E];
  OS << I->getOpcodeName();
  if (auto *Cmp = dyn_cast<CmpInst>(I))
    OS << ' ' << CmpInst::getPredicateName(Cmp->getPredicate());
  for (unsigned K = 0, N = I->getNumOperands(); K != N; ++K) {
    OS << (K ? ", " : " ");
    I->getOperand(K)->printAsOperand(OS, /*PrintType=*/false);
  }
  if (isa<CastInst>(I))
    OS << " to " << *I->getType();
}

} // namespace compalgo
