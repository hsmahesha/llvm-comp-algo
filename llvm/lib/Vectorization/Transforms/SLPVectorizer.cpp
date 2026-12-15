//===- SLPVectorizer.cpp - Superword-level parallelism --------------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// SLP vectorization from seeds of 4 consecutive stores. The explanation is
// in include/CompAlgo/Vectorization/Transforms/SLPVectorizer.h; the section
// numbers below refer to it.
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes=vectorize-slp -S test.ll
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Vectorization/Transforms/SLPVectorizer.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/DerivedTypes.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/GlobalVariable.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Operator.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Support/Debug.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Transforms/Utils/Local.h"
#include <memory>

using namespace llvm;

#define DEBUG_TYPE "vectorize-slp"

namespace compalgo {

namespace {

constexpr unsigned VF = 4;

//===----------------------------------------------------------------------===//
// Addresses (section 2)
//===----------------------------------------------------------------------===//

/// &Base[Prefix...][Var + Offset], one element of the accessed type.
struct Address {
  Value *Base = nullptr;
  Type *ArrayTy = nullptr;
  SmallVector<Value *, 4> Prefix;
  Value *Var = nullptr; // Null if the last index is a constant.
  int64_t Offset = 0;

  bool sameRow(const Address &O) const {
    return Base == O.Base && ArrayTy == O.ArrayTy && Prefix == O.Prefix &&
           Var == O.Var;
  }
};

/// \p V as Var + Offset, Offset a constant.
std::pair<Value *, int64_t> splitOffset(Value *V) {
  if (auto *C = dyn_cast<ConstantInt>(V))
    return {nullptr, C->getSExtValue()};
  if (auto *BO = dyn_cast<BinaryOperator>(V))
    if (auto *C = dyn_cast<ConstantInt>(BO->getOperand(1))) {
      bool IsAdd = BO->getOpcode() == Instruction::Add ||
                   (BO->getOpcode() == Instruction::Or &&
                    cast<PossiblyDisjointInst>(BO)->isDisjoint());
      if (IsAdd || BO->getOpcode() == Instruction::Sub) {
        auto [Var, Off] = splitOffset(BO->getOperand(0));
        int64_t D = C->getSExtValue();
        return {Var, IsAdd ? Off + D : Off - D};
      }
    }
  return {V, 0};
}

std::optional<Address> addressOf(Value *Ptr, Type *AccessTy) {
  auto *GEP = dyn_cast<GetElementPtrInst>(Ptr);
  if (!GEP || GEP->getNumIndices() == 0 ||
      GEP->getResultElementType() != AccessTy)
    return std::nullopt;
  Address A;
  A.Base = GEP->getPointerOperand();
  A.ArrayTy = GEP->getSourceElementType();
  A.Prefix.append(GEP->idx_begin(), GEP->idx_end() - 1);
  std::tie(A.Var, A.Offset) = splitOffset(*(GEP->idx_end() - 1));
  return A;
}

/// Are the 4 accesses at consecutive addresses, lane 0 first?
bool areConsecutive(ArrayRef<Instruction *> Accesses) {
  std::optional<Address> First;
  for (unsigned Lane = 0; Lane < Accesses.size(); ++Lane) {
    Instruction *I = Accesses[Lane];
    Type *Ty = isa<StoreInst>(I)
                   ? cast<StoreInst>(I)->getValueOperand()->getType()
                   : I->getType();
    std::optional<Address> A = addressOf(getLoadStorePointerOperand(I), Ty);
    if (!A)
      return false;
    if (!First)
      First = A;
    else if (!A->sameRow(*First) || A->Offset != First->Offset + Lane)
      return false;
  }
  return true;
}

bool isIdentifiedObject(const Value *V) {
  if (isa<AllocaInst>(V) || isa<GlobalVariable>(V))
    return true;
  auto *A = dyn_cast<Argument>(V);
  return A && A->hasNoAliasAttr();
}

/// The pointer an access indexes from (section 5).
Value *baseOf(Instruction *Access) {
  Value *Ptr = getLoadStorePointerOperand(Access);
  if (auto *GEP = dyn_cast<GetElementPtrInst>(Ptr))
    return GEP->getPointerOperand();
  return Ptr;
}

bool mayAlias(Value *A, Value *B) {
  return A == B || !isIdentifiedObject(A) || !isIdentifiedObject(B);
}

//===----------------------------------------------------------------------===//
// The tree (sections 3 and 4)
//===----------------------------------------------------------------------===//

struct Node {
  enum KindTy { Store, Vector, Load, Constant, Splat, Gather };
  KindTy Kind = Gather;
  SmallVector<Value *, VF> Lanes;
  SmallVector<Node *, 2> Operands;
};

class SLPTree {
public:
  explicit SLPTree(ArrayRef<StoreInst *> Seed);

  /// Section 4: the instructions saved, minus the cost of gathers.
  int cost() const;
  /// Section 5.
  bool isMemoryOrderSafe() const;
  void vectorize();

private:
  Node *build(ArrayRef<Value *> Lanes);
  Value *emit(Node *N, IRBuilder<> &B);

  BasicBlock *BB;
  SmallVector<StoreInst *, VF> Stores;
  std::vector<std::unique_ptr<Node>> Nodes;
  Node *Root = nullptr;
  /// The scalar instructions the tree replaces.
  SmallPtrSet<Instruction *, 16> InTree;
};

SLPTree::SLPTree(ArrayRef<StoreInst *> Seed)
    : BB(Seed[0]->getParent()), Stores(Seed.begin(), Seed.end()) {
  Nodes.push_back(std::make_unique<Node>());
  Root = Nodes.back().get();
  Root->Kind = Node::Store;
  SmallVector<Value *, VF> Values;
  for (StoreInst *S : Stores) {
    Root->Lanes.push_back(S);
    InTree.insert(S);
    Values.push_back(S->getValueOperand());
  }
  Root->Operands.push_back(build(Values));
}

Node *SLPTree::build(ArrayRef<Value *> Lanes) {
  Nodes.push_back(std::make_unique<Node>());
  Node *N = Nodes.back().get();
  N->Lanes.assign(Lanes.begin(), Lanes.end());

  if (llvm::all_of(Lanes, [](Value *V) { return isa<llvm::Constant>(V); })) {
    N->Kind = Node::Constant;
    return N;
  }
  if (llvm::all_equal(Lanes)) {
    N->Kind = Node::Splat;
    return N;
  }

  // Instructions of this block, each used once (by the bundle above), and
  // not already in the tree.
  SmallVector<Instruction *, VF> Insts;
  for (Value *V : Lanes) {
    auto *I = dyn_cast<Instruction>(V);
    if (!I || I->getParent() != BB || !I->hasOneUse() || InTree.contains(I))
      return N; // A gather.
    Insts.push_back(I);
  }

  if (llvm::all_of(Insts, [](Instruction *I) {
        auto *LI = dyn_cast<LoadInst>(I);
        return LI && LI->isSimple();
      })) {
    if (!areConsecutive(Insts))
      return N;
    N->Kind = Node::Load;
    InTree.insert(Insts.begin(), Insts.end());
    return N;
  }

  Instruction *I0 = Insts[0];
  bool Supported = isa<BinaryOperator>(I0) || isa<UnaryOperator>(I0) ||
                   isa<CastInst>(I0) || isa<CmpInst>(I0);
  if (!Supported ||
      !(I0->getType()->isIntegerTy() || I0->getType()->isFloatingPointTy()))
    return N;
  for (Instruction *I : Insts)
    if (!I->isSameOperationAs(I0))
      return N; // Not isomorphic: a gather.

  N->Kind = Node::Vector;
  InTree.insert(Insts.begin(), Insts.end());
  for (unsigned Op = 0; Op < I0->getNumOperands(); ++Op) {
    SmallVector<Value *, VF> OpLanes;
    for (Instruction *I : Insts)
      OpLanes.push_back(I->getOperand(Op));
    N->Operands.push_back(build(OpLanes));
  }
  return N;
}

int SLPTree::cost() const {
  int Saved = 0;
  for (const auto &N : Nodes)
    switch (N->Kind) {
    case Node::Store:
    case Node::Vector:
    case Node::Load:
      Saved += VF - 1;
      break;
    case Node::Constant:
      break;
    case Node::Splat:
      Saved -= 1;
      break;
    case Node::Gather:
      Saved -= VF;
      break;
    }
  return Saved;
}

bool SLPTree::isMemoryOrderSafe() const {
  // The region: from the first instruction of the tree to the last store.
  Instruction *First = nullptr, *Last = nullptr;
  for (Instruction &I : *BB) {
    if (!InTree.contains(&I))
      continue;
    if (!First)
      First = &I;
    if (isa<StoreInst>(I))
      Last = &I;
  }
  // Writes other than the seed's would be reordered with it. A read after
  // a seed store must not read what the store wrote, since the store now
  // moves below it.
  bool AfterAStore = false;
  for (auto It = First->getIterator(); &*It != Last; ++It) {
    Instruction &I = *It;
    if (isa<StoreInst>(I) && InTree.contains(&I)) {
      AfterAStore = true;
    } else if (isa<LoadInst>(I)) {
      if (AfterAStore && mayAlias(baseOf(&I), baseOf(Stores[0]))) {
        LLVM_DEBUG(dbgs() << "  a load after a store it may read:" << I
                          << '\n');
        return false;
      }
    } else if (I.mayReadOrWriteMemory()) {
      LLVM_DEBUG(dbgs() << "  another memory access in between:" << I << '\n');
      return false;
    }
  }
  return true;
}

Value *SLPTree::emit(Node *N, IRBuilder<> &B) {
  Value *L0 = N->Lanes[0];
  switch (N->Kind) {
  case Node::Constant: {
    SmallVector<llvm::Constant *, VF> Cs;
    for (Value *V : N->Lanes)
      Cs.push_back(cast<llvm::Constant>(V));
    return ConstantVector::get(Cs);
  }
  case Node::Splat:
    return B.CreateVectorSplat(VF, L0);
  case Node::Gather: {
    Value *V = PoisonValue::get(FixedVectorType::get(L0->getType(), VF));
    for (unsigned Lane = 0; Lane < VF; ++Lane)
      V = B.CreateInsertElement(V, N->Lanes[Lane], uint64_t(Lane));
    return V;
  }
  case Node::Load: {
    auto *LI = cast<LoadInst>(L0);
    return B.CreateAlignedLoad(FixedVectorType::get(LI->getType(), VF),
                               LI->getPointerOperand(), LI->getAlign(),
                               LI->getName() + ".vec");
  }
  case Node::Store: {
    auto *SI = cast<StoreInst>(L0);
    return B.CreateAlignedStore(emit(N->Operands[0], B),
                                SI->getPointerOperand(), SI->getAlign());
  }
  case Node::Vector:
    break;
  }
  auto *I0 = cast<Instruction>(L0);
  std::string Name = (I0->getName() + ".vec").str();
  SmallVector<Value *, 2> Ops;
  for (Node *Op : N->Operands)
    Ops.push_back(emit(Op, B));
  Value *V;
  if (auto *BO = dyn_cast<BinaryOperator>(I0))
    V = B.CreateBinOp(BO->getOpcode(), Ops[0], Ops[1], Name);
  else if (auto *UO = dyn_cast<UnaryOperator>(I0))
    V = B.CreateUnOp(UO->getOpcode(), Ops[0], Name);
  else if (auto *CI = dyn_cast<CastInst>(I0))
    V = B.CreateCast(CI->getOpcode(), Ops[0],
                     FixedVectorType::get(CI->getType(), VF), Name);
  else
    V = B.CreateCmp(cast<CmpInst>(I0)->getPredicate(), Ops[0], Ops[1], Name);
  // Keep only the flags (nsw, nuw, ...) all four lanes have.
  if (auto *VI = dyn_cast<Instruction>(V)) {
    VI->copyIRFlags(I0);
    for (Value *Lane : N->Lanes)
      VI->andIRFlags(Lane);
  }
  return V;
}

void SLPTree::vectorize() {
  // Section 5: everything moves down to the last store.
  StoreInst *Last = Stores[0];
  for (StoreInst *S : Stores)
    if (Last->comesBefore(S))
      Last = S;
  IRBuilder<> B(Last);
  emit(Root, B);
  // The scalar addresses, to erase too once their accesses are gone.
  SmallVector<WeakTrackingVH, 16> Addresses;
  for (Instruction *I : InTree)
    if (Value *Ptr = getLoadStorePointerOperand(I))
      Addresses.push_back(Ptr);
  for (StoreInst *S : Stores)
    S->eraseFromParent();
  // The scalar tree is dead now; erase it, users first.
  for (bool Erased = true; Erased;) {
    Erased = false;
    SmallVector<Instruction *, 16> Left(InTree.begin(), InTree.end());
    for (Instruction *I : Left)
      if (!isa<StoreInst>(I) && I->use_empty()) {
        InTree.erase(I);
        I->eraseFromParent();
        Erased = true;
      }
  }
  for (WeakTrackingVH &V : Addresses)
    if (auto *I = dyn_cast_or_null<Instruction>(V))
      if (isInstructionTriviallyDead(I))
        I->eraseFromParent();
}

/// Section 2: groups of 4 stores at consecutive addresses, in \p BB.
SmallVector<SmallVector<StoreInst *, VF>, 4> findSeeds(BasicBlock &BB) {
  // Rows of stores with the same base, prefix and variable.
  SmallVector<std::pair<Address, SmallVector<std::pair<int64_t, StoreInst *>>>,
              4>
      Rows;
  for (Instruction &I : BB) {
    auto *SI = dyn_cast<StoreInst>(&I);
    if (!SI || !SI->isSimple())
      continue;
    Type *Ty = SI->getValueOperand()->getType();
    if (!Ty->isIntegerTy() && !Ty->isFloatingPointTy())
      continue;
    std::optional<Address> A = addressOf(SI->getPointerOperand(), Ty);
    if (!A)
      continue;
    auto It = llvm::find_if(Rows, [&](auto &R) { return R.first.sameRow(*A); });
    if (It == Rows.end()) {
      Rows.push_back({*A, {}});
      It = Rows.end() - 1;
    }
    It->second.push_back({A->Offset, SI});
  }

  // Runs of 4 consecutive offsets, lane 0 first.
  SmallVector<SmallVector<StoreInst *, VF>, 4> Seeds;
  for (auto &[A, Stores] : Rows) {
    llvm::stable_sort(Stores,
                      [](auto &X, auto &Y) { return X.first < Y.first; });
    for (unsigned I = 0; I + VF <= Stores.size();) {
      bool Run = true;
      for (unsigned K = 1; K < VF; ++K)
        Run &= Stores[I + K].first == Stores[I].first + K;
      if (!Run) {
        ++I;
        continue;
      }
      SmallVector<StoreInst *, VF> Seed;
      for (unsigned K = 0; K < VF; ++K)
        Seed.push_back(Stores[I + K].second);
      Seeds.push_back(Seed);
      I += VF;
    }
  }
  return Seeds;
}

} // namespace

PreservedAnalyses SLPVectorizerPass::run(Function &F,
                                         FunctionAnalysisManager &FAM) {
  bool Changed = false;
  for (BasicBlock &BB : F)
    for (auto &Seed : findSeeds(BB)) {
      SLPTree Tree(Seed);
      int Cost = Tree.cost();
      LLVM_DEBUG(dbgs() << "vectorize-slp: seed" << *Seed[0]
                        << "\n  saving: " << Cost << '\n');
      if (Cost <= 0 || !Tree.isMemoryOrderSafe())
        continue;
      Tree.vectorize();
      Changed = true;
    }
  if (!Changed)
    return PreservedAnalyses::all();
  assert(!verifyFunction(F, &errs()) && "vectorize-slp broke the IR");
  return PreservedAnalyses::none();
}

} // namespace compalgo
