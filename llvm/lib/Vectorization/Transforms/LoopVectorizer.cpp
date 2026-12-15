//===- LoopVectorizer.cpp - Loop vectorization ----------------------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Loop vectorization by 4 with a scalar epilogue. The explanation is in
// include/CompAlgo/Vectorization/Transforms/LoopVectorizer.h; the section
// numbers below refer to it.
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes=vectorize-loops -S test.ll
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Vectorization/Transforms/LoopVectorizer.h"
#include "CompAlgo/Dependence/Analysis/Dependences.h"
#include "CompAlgo/Essentials/Analysis/NaturalLoops.h"
#include "CompAlgo/Loops/Analysis/InductionVariables.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/DerivedTypes.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Support/Debug.h"
#include "llvm/Support/raw_ostream.h"

using namespace llvm;

#define DEBUG_TYPE "vectorize-loops"

namespace compalgo {

namespace {

constexpr unsigned VF = 4;

class LoopVectorizer {
public:
  LoopVectorizer(const NaturalLoop &L, const InductionVariables &IV,
                 const Dependences &Deps)
      : L(L), IV(IV), Deps(Deps) {}

  bool run();

private:
  bool checkHeader();
  bool checkBody();
  bool checkDependences() const;
  bool isUniform(Value *V);
  bool isIVPlusUniform(Value *V);
  bool isConsecutive(Value *Ptr, Type *AccessTy);
  bool inLoop(const Value *V) const {
    auto *I = dyn_cast<Instruction>(V);
    return I && L.contains(I->getParent());
  }
  void transform();
  Value *vec(Value *V);
  Value *scalar(Value *V);

  const NaturalLoop &L;
  const InductionVariables &IV;
  const Dependences &Deps;

  BasicBlock *Header = nullptr, *Body = nullptr;
  PHINode *IVPhi = nullptr;
  Value *Bound = nullptr;
  /// The predicate on which the vector loop leaves, for (lane 3, Bound).
  CmpInst::Predicate VecLeave = CmpInst::BAD_ICMP_PREDICATE;
  /// Section 4: each reduction phi and its update `add phi, x`.
  SmallVector<std::pair<PHINode *, BinaryOperator *>, 2> Reductions;
  DenseMap<Value *, bool> UniformMemo;

  // During the transformation.
  IRBuilder<> *B = nullptr;
  PHINode *VecIV = nullptr;
  DenseMap<Value *, Value *> VecOf, ScalarOf;
};

#define REFUSE(MSG)                                                            \
  do {                                                                         \
    LLVM_DEBUG(dbgs() << "  not vectorized: " << MSG << '\n');                 \
    return false;                                                              \
  } while (false)

/// Section 6: the shape, the IV and its exit test, the reductions.
bool LoopVectorizer::checkHeader() {
  if (L.Blocks.size() != 2 || !L.Preheader || L.Latches.size() != 1 ||
      L.Latches[0] == L.Header || L.Exits.size() != 1 ||
      !isa<UncondBrInst>(L.Preheader->getTerminator()))
    REFUSE("not an innermost two-block loop with a preheader");
  Header = L.Header;
  Body = L.Latches[0];
  const InductionVariables::TripCount *TC = IV.getTripCount(L);
  if (!TC || TC->Cmp->getParent() != Header)
    REFUSE("no exit test in the header");
  ICmpInst *Cmp = TC->Cmp;

  // The exit test: the IV phi against a uniform bound.
  unsigned NumPhis = 0;
  for (PHINode &Phi : Header->phis()) {
    (void)Phi;
    ++NumPhis;
  }
  if (Header->size() != NumPhis + 2)
    REFUSE("the header computes more than the exit test");
  CmpInst::Predicate Leave =
      TC->ExitOnTrue ? Cmp->getPredicate() : Cmp->getInversePredicate();
  IVPhi = dyn_cast<PHINode>(Cmp->getOperand(0));
  Bound = Cmp->getOperand(1);
  if (!IVPhi || IVPhi->getParent() != Header) {
    IVPhi = dyn_cast<PHINode>(Cmp->getOperand(1));
    Bound = Cmp->getOperand(0);
    Leave = CmpInst::getSwappedPredicate(Leave);
  }
  if (!IVPhi || IVPhi->getParent() != Header || inLoop(Bound))
    REFUSE("the exit test does not compare the IV with an invariant");
  const Recurrence *Rec = IV.getRecurrence(IVPhi);
  if (!Rec || !Rec->IsBasic || !Rec->Step.isConstant() || Rec->Step.Const != 1)
    REFUSE("the IV does not count up by 1");
  switch (Leave) {
  case CmpInst::ICMP_EQ: // i == n, from below: i + 3 >=u n is past it.
  case CmpInst::ICMP_UGE:
    VecLeave = CmpInst::ICMP_UGE;
    break;
  case CmpInst::ICMP_SGE:
    VecLeave = CmpInst::ICMP_SGE;
    break;
  default:
    REFUSE("an exit test other than ==, >=");
  }

  // Section 4: every other phi is an integer add reduction.
  for (PHINode &Phi : Header->phis()) {
    if (&Phi == IVPhi)
      continue;
    auto *Update = dyn_cast<BinaryOperator>(Phi.getIncomingValueForBlock(Body));
    if (!Phi.getType()->isIntegerTy() || !Update ||
        Update->getOpcode() != Instruction::Add ||
        Update->getParent() != Body ||
        // Inside the loop only the update uses the phi; uses after the
        // loop read the scalar loop's final value, which stays right.
        llvm::any_of(Phi.users(),
                     [&](User *U) { return U != Update && inLoop(U); }) ||
        (Update->getOperand(0) != &Phi && Update->getOperand(1) != &Phi) ||
        llvm::any_of(Update->users(), [&](User *U) { return U != &Phi; }))
      REFUSE("a header phi that is neither the IV nor an add reduction");
    Reductions.push_back({&Phi, Update});
  }
  return true;
}

bool LoopVectorizer::isUniform(Value *V) {
  if (!inLoop(V))
    return true;
  auto It = UniformMemo.find(V);
  if (It != UniformMemo.end())
    return It->second;
  auto *I = cast<Instruction>(V);
  bool U;
  if (isa<PHINode>(I) || isa<StoreInst>(I) || I->isTerminator())
    U = false;
  else if (auto *LI = dyn_cast<LoadInst>(I))
    U = isUniform(LI->getPointerOperand());
  else
    U = llvm::all_of(I->operands(), [&](Value *Op) { return isUniform(Op); });
  UniformMemo[V] = U;
  return U;
}

/// The IV plus a uniform value: lane l of it is lane 0's plus l.
bool LoopVectorizer::isIVPlusUniform(Value *V) {
  if (V == IVPhi)
    return true;
  if (isa<SExtInst>(V) || isa<ZExtInst>(V))
    return isIVPlusUniform(cast<Instruction>(V)->getOperand(0));
  auto *BO = dyn_cast<BinaryOperator>(V);
  if (!BO || !inLoop(BO))
    return false;
  Value *A = BO->getOperand(0), *C = BO->getOperand(1);
  if (BO->getOpcode() == Instruction::Add)
    return (isIVPlusUniform(A) && isUniform(C)) ||
           (isUniform(A) && isIVPlusUniform(C));
  if (BO->getOpcode() == Instruction::Sub)
    return isIVPlusUniform(A) && isUniform(C);
  return false;
}

/// Section 3: &Base[u1]...[i + u], one element of \p AccessTy apart.
bool LoopVectorizer::isConsecutive(Value *Ptr, Type *AccessTy) {
  auto *GEP = dyn_cast<GetElementPtrInst>(Ptr);
  if (!GEP || GEP->getNumIndices() == 0 ||
      GEP->getResultElementType() != AccessTy ||
      !isUniform(GEP->getPointerOperand()))
    return false;
  for (auto It = GEP->idx_begin(); It + 1 != GEP->idx_end(); ++It)
    if (!isUniform(*It))
      return false;
  return isIVPlusUniform(*(GEP->idx_end() - 1));
}

bool LoopVectorizer::checkBody() {
  auto Widenable = [](Type *T) {
    return T->isIntegerTy() || T->isFloatingPointTy();
  };
  for (Instruction &I : *Body) {
    if (I.isTerminator() || isUniform(&I))
      continue;
    if (auto *LI = dyn_cast<LoadInst>(&I)) {
      if (!LI->isSimple() || !Widenable(LI->getType()) ||
          !isConsecutive(LI->getPointerOperand(), LI->getType()))
        REFUSE("a load that is not consecutive: " << I);
    } else if (auto *SI = dyn_cast<StoreInst>(&I)) {
      Value *Val = SI->getValueOperand();
      if (!SI->isSimple() || !Widenable(Val->getType()) ||
          !isConsecutive(SI->getPointerOperand(), Val->getType()))
        REFUSE("a store that is not consecutive: " << I);
    } else if (isa<GetElementPtrInst>(I)) {
      // An address: only for loads and stores (checked there).
      for (User *U : I.users())
        if (getLoadStorePointerOperand(U) != &I)
          REFUSE("an address used as a value: " << I);
    } else if (I.mayReadOrWriteMemory() || I.mayHaveSideEffects()) {
      REFUSE("a call or other side effect: " << I);
    } else if (!(isa<BinaryOperator>(I) || isa<UnaryOperator>(I) ||
                 isa<CastInst>(I) || isa<CmpInst>(I) || isa<SelectInst>(I)) ||
               !Widenable(I.getType()->getScalarType())) {
      REFUSE("an instruction that is not widened here: " << I);
    }
  }
  return true;
}

/// Section 2.
bool LoopVectorizer::checkDependences() const {
  for (const Dependence &D : Deps.dependences()) {
    if (!L.contains(D.Src->getParent()))
      continue;
    if (D.Confused)
      REFUSE("unknown aliasing (LLVM would add runtime checks)");
    unsigned Level = D.carriedLevel();
    if (Level == 0 || D.Loops[Level - 1] != &L)
      continue; // Not carried by this loop.
    std::optional<int64_t> Distance = D.Vector[Level - 1].Distance;
    if (Distance && *Distance >= int64_t(VF))
      continue;
    if (D.Src != D.Sink && D.Src->comesBefore(D.Sink))
      continue; // Lexically forward.
    LLVM_DEBUG(dbgs() << "  not vectorized: a backward dependence:" << *D.Src
                      << "  ->" << *D.Sink << '\n');
    return false;
  }
  return true;
}

/// Section 3: the lane 0 value of \p V, computed in the vector body.
Value *LoopVectorizer::scalar(Value *V) {
  if (!inLoop(V))
    return V;
  if (V == IVPhi)
    return VecIV;
  if (Value *S = ScalarOf.lookup(V))
    return S;
  auto *I = cast<Instruction>(V);
  assert(!isa<PHINode>(I) && !isa<LoadInst>(I) && "computed in order");
  Instruction *Copy = I->clone();
  for (Use &Op : Copy->operands())
    Op.set(scalar(Op.get()));
  B->Insert(Copy, I->getName());
  ScalarOf[V] = Copy;
  return Copy;
}

/// Section 3: the <4 x T> value of \p V, computed in the vector body.
Value *LoopVectorizer::vec(Value *V) {
  if (Value *W = VecOf.lookup(V))
    return W;
  Value *W;
  if (V == IVPhi) {
    // <i, i + 1, i + 2, i + 3>.
    SmallVector<Constant *, VF> Steps;
    for (unsigned Lane = 0; Lane < VF; ++Lane)
      Steps.push_back(ConstantInt::get(IVPhi->getType(), Lane));
    W = B->CreateAdd(B->CreateVectorSplat(VF, VecIV),
                     ConstantVector::get(Steps), IVPhi->getName() + ".vec");
  } else if (isUniform(V)) {
    W = B->CreateVectorSplat(VF, scalar(V));
  } else {
    auto *I = cast<Instruction>(V);
    std::string Name = (I->getName() + ".vec").str();
    if (auto *BO = dyn_cast<BinaryOperator>(I)) {
      W = B->CreateBinOp(BO->getOpcode(), vec(BO->getOperand(0)),
                         vec(BO->getOperand(1)), Name);
      cast<Instruction>(W)->copyIRFlags(BO);
    } else if (auto *UO = dyn_cast<UnaryOperator>(I)) {
      W = B->CreateUnOp(UO->getOpcode(), vec(UO->getOperand(0)), Name);
    } else if (auto *CI = dyn_cast<CastInst>(I)) {
      W = B->CreateCast(CI->getOpcode(), vec(CI->getOperand(0)),
                        FixedVectorType::get(CI->getType(), VF), Name);
    } else if (auto *Cmp = dyn_cast<CmpInst>(I)) {
      W = B->CreateCmp(Cmp->getPredicate(), vec(Cmp->getOperand(0)),
                       vec(Cmp->getOperand(1)), Name);
    } else {
      auto *Sel = cast<SelectInst>(I);
      W = B->CreateSelect(vec(Sel->getCondition()), vec(Sel->getTrueValue()),
                          vec(Sel->getFalseValue()), Name);
    }
  }
  VecOf[V] = W;
  return W;
}

/// Section 5.
void LoopVectorizer::transform() {
  Function *F = Header->getParent();
  LLVMContext &Ctx = F->getContext();
  BasicBlock *Preheader = L.Preheader;
  auto *VecHeader = BasicBlock::Create(Ctx, "vector.header", F, Header);
  auto *VecBody = BasicBlock::Create(Ctx, "vector.body", F, Header);
  auto *Middle = BasicBlock::Create(Ctx, "middle", F, Header);
  Preheader->getTerminator()->setSuccessor(0, VecHeader);
  IRBuilder<> Builder(*F->getParent());
  B = &Builder;

  // The vector header: the IV by 4, the partial sums, the lane 3 test.
  Type *IVTy = IVPhi->getType();
  Builder.SetInsertPoint(VecHeader);
  VecIV = Builder.CreatePHI(IVTy, 2, IVPhi->getName() + ".vec.iv");
  for (auto &[Phi, Update] : Reductions)
    VecOf[Phi] = Builder.CreatePHI(FixedVectorType::get(Phi->getType(), VF), 2,
                                   Phi->getName() + ".vec");
  Value *Last = Builder.CreateAdd(VecIV, ConstantInt::get(IVTy, VF - 1),
                                  IVPhi->getName() + ".last");
  Value *Done = Builder.CreateICmp(VecLeave, Last, Bound, "vec.done");
  Builder.CreateCondBr(Done, Middle, VecBody);

  // The vector body: loads and stores in program order, the rest as needed.
  Builder.SetInsertPoint(VecBody);
  for (Instruction &I : *Body) {
    if (auto *LI = dyn_cast<LoadInst>(&I)) {
      if (isUniform(LI)) {
        Instruction *Copy = LI->clone();
        Copy->setOperand(0, scalar(LI->getPointerOperand()));
        Builder.Insert(Copy, LI->getName());
        ScalarOf[LI] = Copy;
      } else {
        VecOf[LI] =
            Builder.CreateAlignedLoad(FixedVectorType::get(LI->getType(), VF),
                                      scalar(LI->getPointerOperand()),
                                      LI->getAlign(), LI->getName() + ".vec");
      }
    } else if (auto *SI = dyn_cast<StoreInst>(&I)) {
      Builder.CreateAlignedStore(vec(SI->getValueOperand()),
                                 scalar(SI->getPointerOperand()),
                                 SI->getAlign());
    }
  }
  SmallVector<Value *, 2> Partial;
  for (auto &[Phi, Update] : Reductions)
    Partial.push_back(vec(Update));
  Value *NextIV = Builder.CreateAdd(VecIV, ConstantInt::get(IVTy, VF),
                                    IVPhi->getName() + ".vec.iv.next");
  Builder.CreateBr(VecHeader);

  // The phis' incoming values. A partial sum starts at <s0, 0, 0, 0>.
  Value *Start = IVPhi->getIncomingValueForBlock(Preheader);
  VecIV->addIncoming(Start, Preheader);
  VecIV->addIncoming(NextIV, VecBody);
  Builder.SetInsertPoint(Preheader->getTerminator());
  for (unsigned R = 0; R < Reductions.size(); ++R) {
    PHINode *Phi = Reductions[R].first;
    auto *VecPhi = cast<PHINode>(VecOf[Phi]);
    Value *Init = Builder.CreateInsertElement(
        Constant::getNullValue(VecPhi->getType()),
        Phi->getIncomingValueForBlock(Preheader), uint64_t(0));
    VecPhi->addIncoming(Init, Preheader);
    VecPhi->addIncoming(Partial[R], VecBody);
  }

  // The middle block: horizontal sums, then the scalar epilogue starts
  // where the vector loop stopped.
  Builder.SetInsertPoint(Middle);
  SmallVector<Value *, 2> Sums;
  for (auto &[Phi, Update] : Reductions) {
    Sums.push_back(Builder.CreateAddReduce(VecOf[Phi]));
    Sums.back()->setName(Phi->getName() + ".sum");
  }
  Builder.CreateBr(Header);
  auto Restart = [&](PHINode *Phi, Value *V) {
    int Idx = Phi->getBasicBlockIndex(Preheader);
    Phi->setIncomingBlock(Idx, Middle);
    Phi->setIncomingValue(Idx, V);
  };
  Restart(IVPhi, VecIV);
  for (unsigned R = 0; R < Reductions.size(); ++R)
    Restart(Reductions[R].first, Sums[R]);
}

bool LoopVectorizer::run() {
  LLVM_DEBUG(dbgs() << "vectorize-loops: %" << L.Header->getName() << '\n');
  if (!checkHeader() || !checkBody() || !checkDependences())
    return false;
  LLVM_DEBUG(dbgs() << "  vectorized by " << VF << '\n');
  transform();
  return true;
}

} // namespace

PreservedAnalyses LoopVectorizerPass::run(Function &F,
                                          FunctionAnalysisManager &FAM) {
  const NaturalLoops &NL = FAM.getResult<NaturalLoopsAnalysis>(F);
  const InductionVariables &IV = FAM.getResult<InductionVariablesAnalysis>(F);
  const Dependences &Deps = FAM.getResult<DependencesAnalysis>(F);

  SmallVector<unsigned, 8> Children(NL.loops().size(), 0);
  for (const NaturalLoop &L : NL.loops())
    if (L.Parent >= 0)
      ++Children[L.Parent];

  // Innermost loops share no blocks, and vectorizing one leaves the others
  // alone, so the analyses stay right for every loop still to be done.
  bool Changed = false;
  for (const NaturalLoop &L : NL.loops())
    if (Children[&L - NL.loops().begin()] == 0)
      Changed |= LoopVectorizer(L, IV, Deps).run();
  if (!Changed)
    return PreservedAnalyses::all();
  assert(!verifyFunction(F, &errs()) && "vectorize-loops broke the IR");
  return PreservedAnalyses::none();
}

} // namespace compalgo
