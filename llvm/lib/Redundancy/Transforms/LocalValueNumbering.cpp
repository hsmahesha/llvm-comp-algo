//===- LocalValueNumbering.cpp - Value numbering in one block -------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Local value numbering. The explanation, with a worked example, is in
// include/CompAlgo/Redundancy/Transforms/LocalValueNumbering.h; the section
// numbers below refer to it.
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes=local-value-numbering \
//         -S test.ll
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Redundancy/Transforms/LocalValueNumbering.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/Analysis/ConstantFolding.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include <map>
#include <tuple>
#include <utility>
#include <vector>

#ifndef NDEBUG
#include "llvm/IR/Verifier.h"
#include "llvm/Support/raw_ostream.h"
#endif

using namespace llvm;

namespace compalgo {

namespace {

/// The value numbering of one block (section 1). A fresh one per block.
class BlockNumbering {
public:
  explicit BlockNumbering(const DataLayout &DL) : DL(DL) {}

  /// Numbers every instruction of \p BB, replacing the redundant ones.
  /// Returns true if anything changed.
  bool run(BasicBlock &BB) {
    bool Changed = false;
    // make_early_inc_range: the loop may delete the current instruction.
    for (Instruction &I : make_early_inc_range(BB))
      Changed |= visit(I);
    return Changed;
  }

private:
  /// The number of \p V, giving it a new one (and making it the leader)
  /// the first time it is seen.
  unsigned numberOf(Value *V) {
    auto [It, Inserted] = VN.insert({V, Leaders.size()});
    if (Inserted)
      Leaders.push_back(V);
    return It->second;
  }

  /// Replaces \p I by \p V, an equal value available before it, and
  /// deletes I.
  void replace(Instruction &I, Value *V) {
    I.replaceAllUsesWith(V);
    I.eraseFromParent();
  }

  /// Replaces \p I by \p Leader, an earlier instruction of the block with
  /// the same key. Section 4: the leader keeps only the flags both had.
  void replaceByLeader(Instruction &I, Instruction *Leader) {
    assert(Leader->getParent() == I.getParent() && Leader->comesBefore(&I) &&
           "a leader must come before what it replaces, in the block");
    Leader->andIRFlags(&I);
    replace(I, Leader);
  }

  /// Section 2c: \p I as a constant or an existing value, or null.
  Value *simplify(Instruction &I) {
    // All operands constant (by their leaders): fold.
    SmallVector<Constant *, 2> Ops;
    for (Value *Op : I.operands())
      if (auto *C = dyn_cast<Constant>(Leaders[numberOf(Op)]))
        Ops.push_back(C);
    if (Ops.size() == I.getNumOperands()) {
      if (auto *Cmp = dyn_cast<CmpInst>(&I))
        return ConstantFoldCompareInstOperands(Cmp->getPredicate(), Ops[0],
                                               Ops[1], DL);
      return ConstantFoldInstOperands(&I, Ops, DL);
    }

    // Integer identities only (section 5).
    auto *BO = dyn_cast<BinaryOperator>(&I);
    if (!BO || !BO->getType()->isIntOrIntVectorTy())
      return nullptr;
    Value *X = BO->getOperand(0), *Y = BO->getOperand(1);
    auto IsZero = [](Value *V) {
      auto *C = dyn_cast<Constant>(V);
      return C && C->isNullValue();
    };
    auto IsOne = [](Value *V) {
      auto *C = dyn_cast<Constant>(V);
      return C && C->isOneValue();
    };
    Constant *Zero = Constant::getNullValue(BO->getType());
    bool Same = numberOf(X) == numberOf(Y); // Equal values, not just names.
    switch (BO->getOpcode()) {
    case Instruction::Add:
      return IsZero(Y) ? X : IsZero(X) ? Y : nullptr;
    case Instruction::Sub:
      return IsZero(Y) ? X : Same ? Zero : nullptr;
    case Instruction::Mul:
      if (IsZero(X) || IsZero(Y))
        return Zero;
      return IsOne(Y) ? X : IsOne(X) ? Y : nullptr;
    case Instruction::And:
      if (IsZero(X) || IsZero(Y))
        return Zero;
      return Same ? X : nullptr;
    case Instruction::Or:
      return IsZero(Y) ? X : IsZero(X) ? Y : Same ? X : nullptr;
    case Instruction::Xor:
      return Same ? Zero : IsZero(Y) ? X : IsZero(X) ? Y : nullptr;
    default:
      return nullptr;
    }
  }

  /// Section 1: the key of an expression. Opcode, predicate (0 if not a
  /// compare), result type, and operand numbers in canonical order.
  using ExprKey = std::tuple<unsigned, unsigned, Type *, std::vector<unsigned>>;

  ExprKey keyOf(Instruction &I) {
    std::vector<unsigned> Ops;
    for (Value *Op : I.operands())
      Ops.push_back(numberOf(Op));
    unsigned Pred = 0;
    if (auto *Cmp = dyn_cast<CmpInst>(&I)) {
      // Section 2a: put the smaller number first; swap the predicate too.
      CmpInst::Predicate P = Cmp->getPredicate();
      if (Ops[0] > Ops[1]) {
        std::swap(Ops[0], Ops[1]);
        P = CmpInst::getSwappedPredicate(P);
      }
      Pred = P;
    } else if (I.isCommutative() && Ops[0] > Ops[1]) {
      std::swap(Ops[0], Ops[1]); // Section 2a: smaller number first.
    }
    return {I.getOpcode(), Pred, I.getType(), std::move(Ops)};
  }

  bool visit(Instruction &I) {
    // Section 3: memory.
    if (auto *LI = dyn_cast<LoadInst>(&I); LI && LI->isSimple()) {
      MemKey Key{numberOf(LI->getPointerOperand()), LI->getType()};
      auto It = Memory.find(Key);
      if (It != Memory.end()) {
        replace(I, Leaders[It->second]);
        return true;
      }
      Memory[Key] = numberOf(&I);
      return false;
    }
    if (I.mayWriteToMemory()) {
      Memory.clear(); // Any pointer may point where this writes.
      if (auto *SI = dyn_cast<StoreInst>(&I); SI && SI->isSimple()) {
        Value *V = SI->getValueOperand();
        Memory[{numberOf(SI->getPointerOperand()), V->getType()}] = numberOf(V);
      }
      return false;
    }

    // Section 2: expressions.
    if (!isa<BinaryOperator>(I) && !isa<CmpInst>(I) && !isa<CastInst>(I)) {
      if (!I.getType()->isVoidTy())
        numberOf(&I); // A phi, call, alloca, ...: a value of its own.
      return false;
    }
    if (Value *S = simplify(I)) {
      replace(I, Leaders[numberOf(S)]);
      return true;
    }
    auto [It, Inserted] = Table.insert({keyOf(I), 0});
    if (!Inserted) {
      // Only instructions of this block are put in the table.
      replaceByLeader(I, cast<Instruction>(Leaders[It->second]));
      return true;
    }
    It->second = numberOf(&I);
    return false;
  }

  const DataLayout &DL;
  DenseMap<Value *, unsigned> VN;
  SmallVector<Value *, 32> Leaders; // Leaders[N]: the leader of number N.
  std::map<ExprKey, unsigned> Table;
  using MemKey = std::pair<unsigned, Type *>; // (VN of pointer, type)
  std::map<MemKey, unsigned> Memory;
};

} // namespace

PreservedAnalyses LocalValueNumberingPass::run(Function &F,
                                               FunctionAnalysisManager &) {
  bool Changed = false;
  for (BasicBlock &BB : F)
    Changed |= BlockNumbering(F.getDataLayout()).run(BB);

#ifndef NDEBUG
  assert(!verifyFunction(F, &errs()) && "LVN produced invalid IR");
#endif
  if (!Changed)
    return PreservedAnalyses::all();
  // Only instructions inside blocks changed; the CFG did not.
  PreservedAnalyses PA;
  PA.preserveSet<CFGAnalyses>();
  return PA;
}

} // namespace compalgo
