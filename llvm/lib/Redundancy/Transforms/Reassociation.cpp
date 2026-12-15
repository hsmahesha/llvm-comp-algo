//===- Reassociation.cpp - Rank-based reassociation -----------------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The explanation is in
// include/CompAlgo/Redundancy/Transforms/Reassociation.h; the section
// numbers below refer to it.
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Redundancy/Transforms/Reassociation.h"
#include "llvm/ADT/PostOrderIterator.h"
#include "llvm/Analysis/ConstantFolding.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/InstrTypes.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/ValueHandle.h"
#include "llvm/Transforms/Utils/Local.h"
#include <algorithm>

using namespace llvm;

namespace compalgo {

namespace {

/// Section 3: (rank, position); smaller goes first.
using RankKey = std::pair<uint64_t, unsigned>;

class Ranks {
public:
  explicit Ranks(Function &F) {
    unsigned Pos = 0;
    for (Argument &A : F.args())
      Keys[&A] = {A.getArgNo() + 1, Pos++};
    uint64_t BlockRank = 0;
    for (BasicBlock *BB : ReversePostOrderTraversal<Function *>(&F)) {
      BlockRank += 1 << 16;
      for (Instruction &I : *BB) {
        uint64_t R = BlockRank;
        // Computable from its operands: no later than they are.
        if (isa<BinaryOperator>(I) || isa<CastInst>(I) || isa<CmpInst>(I) ||
            isa<GetElementPtrInst>(I) || isa<SelectInst>(I)) {
          R = 0;
          for (Value *Op : I.operands())
            R = std::max(R, get(Op).first);
        }
        Keys[&I] = {R, Pos++};
      }
    }
  }
  /// A node made by the rewrite: ranked like its operands, placed where
  /// \p Like was.
  void addLike(Instruction *New, Instruction *Like) {
    uint64_t R = 0;
    for (Value *Op : New->operands())
      R = std::max(R, get(Op).first);
    Keys[New] = {R, get(Like).second};
  }
  RankKey get(Value *V) const {
    auto It = Keys.find(V);
    return It == Keys.end() ? RankKey{0, 0} : It->second;
  }

private:
  DenseMap<Value *, RankKey> Keys;
};

bool isReassociable(const Instruction *I) {
  return isa<BinaryOperator>(I) && I->isAssociative() && I->isCommutative() &&
         I->getType()->isIntegerTy();
}

/// An interior node of \p Root's tree: same operator, used once (by the
/// tree), in the same block.
bool isInterior(Value *V, const Instruction *Root) {
  auto *I = dyn_cast<Instruction>(V);
  return I && I->getOpcode() == Root->getOpcode() && I->hasOneUse() &&
         I->getParent() == Root->getParent();
}

bool isRoot(const Instruction *I) {
  if (!isReassociable(I))
    return false;
  if (!I->hasOneUse())
    return true;
  auto *User = cast<Instruction>(*I->user_begin());
  return User->getOpcode() != I->getOpcode() ||
         User->getParent() != I->getParent();
}

/// Section 2: the leaves, left to right.
void collectLeaves(Instruction *Root, Value *V, SmallVectorImpl<Value *> &Out,
                   bool IsRoot = true) {
  if (!IsRoot && !isInterior(V, Root)) {
    Out.push_back(V);
    return;
  }
  auto *I = cast<Instruction>(V);
  collectLeaves(Root, I->getOperand(0), Out, false);
  collectLeaves(Root, I->getOperand(1), Out, false);
}

/// Is \p Root already the chain ((L0 op L1) op L2) ... with no flags?
bool isChain(Instruction *Root, ArrayRef<Value *> Leaves) {
  Value *Cur = Root;
  for (unsigned K = Leaves.size() - 1; K > 0; --K) {
    auto *I = dyn_cast<Instruction>(Cur);
    if (!I || (I != Root && !isInterior(I, Root)) ||
        I->getOperand(1) != Leaves[K] || I->hasNoSignedWrap() ||
        I->hasNoUnsignedWrap())
      return false;
    Cur = I->getOperand(0);
  }
  return Cur == Leaves[0];
}

/// Rewrites the tree at \p Root; true if it changed.
bool reassociate(Instruction *Root, Ranks &R) {
  SmallVector<Value *, 8> Leaves;
  collectLeaves(Root, Root, Leaves);

  // Constants folded into one, last.
  auto Opcode = Instruction::BinaryOps(Root->getOpcode());
  const DataLayout &DL = Root->getDataLayout();
  Constant *C = nullptr;
  unsigned NumConsts = 0;
  SmallVector<Value *, 8> Sorted;
  for (Value *L : Leaves) {
    if (auto *LC = dyn_cast<Constant>(L)) {
      C = C ? ConstantFoldBinaryOpOperands(Opcode, C, LC, DL) : LC;
      ++NumConsts;
    } else {
      Sorted.push_back(L);
    }
  }
  std::stable_sort(Sorted.begin(), Sorted.end(),
                   [&](Value *A, Value *B) { return R.get(A) < R.get(B); });
  if (C && C != ConstantExpr::getBinOpIdentity(Opcode, Root->getType()))
    Sorted.push_back(C);
  if (Sorted.empty())
    Sorted.push_back(C); // All constants, folding to the identity.
  if (NumConsts <= 1 && Sorted.size() == Leaves.size() && isChain(Root, Sorted))
    return false;

  // Section 2: the chain, without overflow flags (section 4).
  Value *Acc = Sorted[0];
  for (unsigned K = 1; K < Sorted.size(); ++K) {
    auto *New = BinaryOperator::Create(
        Opcode, Acc, Sorted[K], Root->getName() + ".part", Root->getIterator());
    R.addLike(New, Root);
    Acc = New;
  }
  if (auto *I = dyn_cast<Instruction>(Acc); I && I != Root)
    I->takeName(Root);
  Root->replaceAllUsesWith(Acc);
  RecursivelyDeleteTriviallyDeadInstructions(Root);
  return true;
}

} // namespace

PreservedAnalyses ReassociationPass::run(Function &F,
                                         FunctionAnalysisManager &) {
  Ranks R(F);
  SmallVector<WeakVH, 32> Roots; // Null once erased.
  for (BasicBlock &BB : F)
    for (Instruction &I : BB)
      if (isRoot(&I))
        Roots.push_back(&I);
  bool Changed = false;
  for (WeakVH &H : Roots)
    if (auto *I = dyn_cast_or_null<Instruction>(H); I && isRoot(I))
      Changed |= reassociate(I, R);
  return Changed ? PreservedAnalyses::none() : PreservedAnalyses::all();
}

} // namespace compalgo
