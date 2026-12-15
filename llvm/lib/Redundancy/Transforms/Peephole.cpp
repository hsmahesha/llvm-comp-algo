//===- Peephole.cpp - Algebraic simplification on a worklist --------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The explanation is in include/CompAlgo/Redundancy/Transforms/Peephole.h;
// the section numbers below refer to it.
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Redundancy/Transforms/Peephole.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/Analysis/ConstantFolding.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/PatternMatch.h"
#include "llvm/Transforms/Utils/Local.h"

using namespace llvm;
using namespace llvm::PatternMatch;

namespace compalgo {

namespace {

/// Section 1: what \p I can be replaced by, or null. The result may be
/// \p I itself, changed in place (section 2), or a new instruction made
/// with \p B, which is placed before \p I.
Value *simplify(Instruction &I, IRBuilder<> &B) {
  Type *Ty = I.getType();
  const DataLayout &DL = I.getDataLayout();

  // Constants: fold.
  if (Constant *C = ConstantFoldInstruction(&I, DL))
    return C;

  // Section 2: constants on the right.
  if (auto *BO = dyn_cast<BinaryOperator>(&I);
      BO && BO->isCommutative() && isa<Constant>(BO->getOperand(0)) &&
      !isa<Constant>(BO->getOperand(1)) && !BO->swapOperands())
    return BO;

  Value *X;
  const APInt *C, *C2;

  // Identities.
  if (match(&I, m_Add(m_Value(X), m_Zero())) ||
      match(&I, m_Sub(m_Value(X), m_Zero())) ||
      match(&I, m_Or(m_Value(X), m_Zero())) ||
      match(&I, m_Xor(m_Value(X), m_Zero())) ||
      match(&I, m_Mul(m_Value(X), m_One())) ||
      match(&I, m_SDiv(m_Value(X), m_One())) ||
      match(&I, m_UDiv(m_Value(X), m_One())) ||
      match(&I, m_And(m_Value(X), m_AllOnes())) ||
      match(&I, m_Shl(m_Value(X), m_Zero())) ||
      match(&I, m_LShr(m_Value(X), m_Zero())) ||
      match(&I, m_AShr(m_Value(X), m_Zero())))
    return X;
  // Annihilators.
  if (match(&I, m_Mul(m_Value(), m_Zero())) ||
      match(&I, m_And(m_Value(), m_Zero())))
    return Constant::getNullValue(Ty);
  // An operand with itself.
  if (match(&I, m_Sub(m_Value(X), m_Deferred(X))) ||
      match(&I, m_Xor(m_Value(X), m_Deferred(X))))
    return Constant::getNullValue(Ty);
  if (match(&I, m_And(m_Value(X), m_Deferred(X))) ||
      match(&I, m_Or(m_Value(X), m_Deferred(X))))
    return X;
  if (auto *Cmp = dyn_cast<ICmpInst>(&I);
      Cmp && Cmp->getOperand(0) == Cmp->getOperand(1))
    return ConstantInt::getBool(Ty, Cmp->isTrueWhenEqual());
  // Double negation.
  if (match(&I, m_Neg(m_Neg(m_Value(X)))))
    return X;

  // Section 2: x - c => x + (-c).
  if (match(&I, m_Sub(m_Value(X), m_APInt(C))))
    return B.CreateAdd(X, ConstantInt::get(Ty, -*C));
  // (x op c1) op c2 => x op (c1 op c2), section 5: no flags.
  if (auto *BO = dyn_cast<BinaryOperator>(&I);
      BO && BO->isAssociative() && BO->isCommutative() &&
      match(BO->getOperand(1), m_APInt(C2))) {
    auto *Inner = dyn_cast<BinaryOperator>(BO->getOperand(0));
    if (Inner && Inner->getOpcode() == BO->getOpcode() && Inner->hasOneUse() &&
        match(Inner->getOperand(1), m_APInt(C))) {
      Constant *Folded = ConstantFoldBinaryOpOperands(
          BO->getOpcode(), cast<Constant>(Inner->getOperand(1)),
          cast<Constant>(BO->getOperand(1)), DL);
      return B.CreateBinOp(BO->getOpcode(), Inner->getOperand(0), Folded);
    }
  }

  // Strength reduction (section 3: only the unsigned divisions).
  if (match(&I, m_Mul(m_Value(X), m_Power2(C))))
    return B.CreateShl(X, C->logBase2());
  if (match(&I, m_UDiv(m_Value(X), m_Power2(C))))
    return B.CreateLShr(X, C->logBase2());
  if (match(&I, m_URem(m_Value(X), m_Power2(C))))
    return B.CreateAnd(X, ConstantInt::get(Ty, *C - 1));

  // Selects.
  if (match(&I, m_Select(m_One(), m_Value(X), m_Value())) ||
      match(&I, m_Select(m_Zero(), m_Value(), m_Value(X))) ||
      match(&I, m_Select(m_Value(), m_Value(X), m_Deferred(X))))
    return X;
  return nullptr;
}

} // namespace

PreservedAnalyses PeepholePass::run(Function &F, FunctionAnalysisManager &) {
  // Section 4.
  SmallSetVector<Instruction *, 32> Worklist;
  for (BasicBlock &BB : F)
    for (Instruction &I : BB)
      Worklist.insert(&I);
  IRBuilder<> B(*F.getParent());
  bool Changed = false;

  while (!Worklist.empty()) {
    Instruction *I = Worklist.pop_back_val();
    if (isInstructionTriviallyDead(I)) {
      for (Value *Op : I->operands())
        if (auto *OpI = dyn_cast<Instruction>(Op))
          Worklist.insert(OpI);
      I->eraseFromParent();
      Changed = true;
      continue;
    }
    B.SetInsertPoint(I);
    Value *V = simplify(*I, B);
    if (!V)
      continue;
    Changed = true;
    for (User *U : I->users())
      Worklist.insert(cast<Instruction>(U));
    if (V == I) { // Changed in place.
      Worklist.insert(I);
      continue;
    }
    if (auto *NewI = dyn_cast<Instruction>(V)) {
      if (!NewI->hasName())
        NewI->takeName(I);
      Worklist.insert(NewI);
    }
    I->replaceAllUsesWith(V);
    Worklist.insert(I); // Now dead: deleted with its operands revisited.
  }
  return Changed ? PreservedAnalyses::none() : PreservedAnalyses::all();
}

} // namespace compalgo
