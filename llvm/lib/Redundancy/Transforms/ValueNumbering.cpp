//===- ValueNumbering.cpp - Scoped value numbering table ------------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The scoped value numbering table. "LVN section N" refers to
// LocalValueNumbering.h, "DVN section N" to DominatorValueNumbering.h.
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Redundancy/Transforms/ValueNumbering.h"
#include "CompAlgo/Foundations/Analysis/DomTree.h"
#include "llvm/Analysis/ConstantFolding.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Instructions.h"

using namespace llvm;

namespace compalgo {

void ValueNumbering::enterScope(bool KeepMemory) {
  ScopeStarts.push_back(TableLog.size());
  if (KeepMemory && !Memory.empty())
    Memory.push_back(Memory.back()); // A copy: the parent's stays intact.
  else
    Memory.emplace_back();
}

void ValueNumbering::exitScope() {
  size_t Start = ScopeStarts.pop_back_val();
  while (TableLog.size() > Start)
    Table.erase(TableLog.pop_back_val());
  Memory.pop_back();
  // Value numbers stay: they are facts about values, true everywhere.
}

/// The number of \p V, giving it a new one (and making it the leader) the
/// first time it is seen.
unsigned ValueNumbering::numberOf(Value *V) {
  auto [It, Inserted] = VN.insert({V, Leaders.size()});
  if (Inserted)
    Leaders.push_back(V);
  return It->second;
}

/// The number of \p V if it is known: a constant, an argument, or an
/// instruction already visited. None for an instruction not yet visited,
/// such as a value coming around a loop's back edge (DVN section 3).
std::optional<unsigned> ValueNumbering::knownNumber(Value *V) {
  if (!isa<Instruction>(V))
    return numberOf(V);
  auto It = VN.find(V);
  if (It == VN.end())
    return std::nullopt;
  return It->second;
}

void ValueNumbering::replace(Instruction &I, Value *V) {
  I.replaceAllUsesWith(V);
  I.eraseFromParent();
}

/// LVN section 4: the leader keeps only the flags both had.
void ValueNumbering::replaceByLeader(Instruction &I, Instruction *Leader) {
#ifndef NDEBUG
  if (Leader->getParent() == I.getParent())
    assert(Leader->comesBefore(&I) && "a leader must come before it");
  else
    assert(DT && DT->dominates(Leader->getParent(), I.getParent()) &&
           "a leader must dominate what it replaces");
#endif
  Leader->andIRFlags(&I);
  replace(I, Leader);
}

/// LVN section 2c: \p I as a constant or an existing value, or null.
Value *ValueNumbering::simplify(Instruction &I) {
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

  // Integer identities only (LVN section 5).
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

/// LVN section 1: the key of an expression.
ValueNumbering::ExprKey ValueNumbering::keyOf(Instruction &I) {
  std::vector<unsigned> Ops;
  for (Value *Op : I.operands())
    Ops.push_back(numberOf(Op));
  unsigned Pred = 0;
  if (auto *Cmp = dyn_cast<CmpInst>(&I)) {
    // LVN section 2a: smaller number first; swap the predicate too.
    CmpInst::Predicate P = Cmp->getPredicate();
    if (Ops[0] > Ops[1]) {
      std::swap(Ops[0], Ops[1]);
      P = CmpInst::getSwappedPredicate(P);
    }
    Pred = P;
  } else if (I.isCommutative() && Ops[0] > Ops[1]) {
    std::swap(Ops[0], Ops[1]); // LVN section 2a: smaller number first.
  }
  return {I.getOpcode(), Pred, I.getType(), std::move(Ops)};
}

/// DVN section 3: meaningless and redundant phis.
bool ValueNumbering::visitPhi(PHINode &Phi) {
  // The number of the value arriving from each predecessor, in the order
  // of the block's predecessor list (the same for every phi of the block).
  BasicBlock *BB = Phi.getParent();
  std::vector<unsigned> Ops;
  for (BasicBlock *Pred : predecessors(BB)) {
    std::optional<unsigned> N = knownNumber(Phi.getIncomingValueForBlock(Pred));
    if (!N) {
      numberOf(&Phi); // DVN section 3: pessimistic, a number of its own.
      return false;
    }
    Ops.push_back(*N);
  }

  // Meaningless: the same value on every edge.
  if (!Ops.empty() && all_equal(Ops)) {
    replace(Phi, Leaders[Ops.front()]);
    return true;
  }

  // Redundant: another phi of this block with the same inputs. The block
  // is part of the key: phis in different blocks merge different paths.
  Ops.insert(Ops.begin(), numberOf(BB));
  ExprKey Key{Instruction::PHI, 0, Phi.getType(), std::move(Ops)};
  auto [It, Inserted] = Table.insert({Key, 0});
  if (!Inserted) {
    replaceByLeader(Phi, cast<Instruction>(Leaders[It->second]));
    return true;
  }
  TableLog.push_back(Key);
  It->second = numberOf(&Phi);
  return false;
}

/// LVN section 3: loads and memory writes. Returns true if \p I was
/// replaced; false if it was handled (or is not about memory).
bool ValueNumbering::visitMemory(Instruction &I) {
  std::map<MemKey, unsigned> &Mem = Memory.back();
  if (auto *LI = dyn_cast<LoadInst>(&I); LI && LI->isSimple()) {
    MemKey Key{numberOf(LI->getPointerOperand()), LI->getType()};
    auto It = Mem.find(Key);
    if (It != Mem.end()) {
      replace(I, Leaders[It->second]);
      return true;
    }
    Mem[Key] = numberOf(&I);
    return false;
  }
  Mem.clear(); // Any pointer may point where this writes.
  if (auto *SI = dyn_cast<StoreInst>(&I); SI && SI->isSimple()) {
    Value *V = SI->getValueOperand();
    Mem[{numberOf(SI->getPointerOperand()), V->getType()}] = numberOf(V);
  }
  return false;
}

bool ValueNumbering::visit(Instruction &I) {
  if (auto *Phi = dyn_cast<PHINode>(&I)) {
    // A phi's inputs come from other blocks. Local value numbering (no
    // dominator tree) sees none of them, and leaves phis alone (LVN
    // section 8).
    if (!DT) {
      numberOf(Phi);
      return false;
    }
    return visitPhi(*Phi);
  }
  if ((isa<LoadInst>(I) && cast<LoadInst>(I).isSimple()) ||
      I.mayWriteToMemory())
    return visitMemory(I);

  // LVN section 2: expressions.
  if (!isa<BinaryOperator>(I) && !isa<CmpInst>(I) && !isa<CastInst>(I)) {
    if (!I.getType()->isVoidTy())
      numberOf(&I); // A call, alloca, ...: a value of its own.
    return false;
  }
  if (Value *S = simplify(I)) {
    replace(I, Leaders[numberOf(S)]);
    return true;
  }
  ExprKey Key = keyOf(I);
  auto [It, Inserted] = Table.insert({Key, 0});
  if (!Inserted) {
    // Only instructions are put in the table.
    replaceByLeader(I, cast<Instruction>(Leaders[It->second]));
    return true;
  }
  TableLog.push_back(Key);
  It->second = numberOf(&I);
  return false;
}

} // namespace compalgo
