//===- LoopInterchange.cpp - Swapping two nested loops --------------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Loop interchange by swapping what two loops count. The explanation is in
// include/CompAlgo/Dependence/Transforms/LoopInterchange.h; the section
// numbers below refer to it.
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes=interchange-loops -S test.ll
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Dependence/Transforms/LoopInterchange.h"
#include "CompAlgo/Dependence/Analysis/Dependences.h"
#include "CompAlgo/Essentials/Analysis/NaturalLoops.h"
#include "CompAlgo/Loops/Analysis/InductionVariables.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Support/Debug.h"
#include "llvm/Support/raw_ostream.h"

using namespace llvm;

#define DEBUG_TYPE "interchange-loops"

namespace compalgo {

namespace {

/// A loop's induction variable, in the shape section 6 requires:
///   Phi = phi [Start, preheader], [Inc, latch]
///   Inc = add Phi, Step
///   Cmp = icmp Pred (Phi or Inc), Bound      (the exit test)
struct LoopIV {
  PHINode *Phi = nullptr;
  BinaryOperator *Inc = nullptr;
  ICmpInst *Cmp = nullptr;
  Value *Start = nullptr;
  ConstantInt *Step = nullptr;
  Value *Bound = nullptr;
  bool ExitOnTrue = false;
  bool CmpOnInc = false; // Cmp tests Inc, not Phi.
  /// Cmp is in the latch, after the body (a do-while loop; a one-block
  /// loop is one), not in the header before it (a while loop).
  bool CmpInLatch = false;
};

/// Is \p V the same on every iteration of \p Nest (defined before it)?
bool isInvariant(const Value *V, const NaturalLoop &Nest) {
  auto *I = dyn_cast<Instruction>(V);
  return !I || !Nest.contains(I->getParent());
}

/// The induction variable of \p L, or nullopt if it is not in section 6's
/// shape. \p Nest is the outer loop of the pair.
std::optional<LoopIV> matchIV(const NaturalLoop &L, const NaturalLoop &Nest,
                              const InductionVariables &IV) {
  if (!L.Preheader || L.Latches.size() != 1)
    return std::nullopt;
  BasicBlock *Latch = L.Latches[0];
  const InductionVariables::TripCount *TC = IV.getTripCount(L);
  if (!TC)
    return std::nullopt;

  LoopIV R;
  auto Phis = L.Header->phis();
  if (std::distance(Phis.begin(), Phis.end()) != 1)
    return std::nullopt; // More than the IV: e.g. a reduction.
  R.Phi = &*Phis.begin();
  if (R.Phi->getNumIncomingValues() != 2)
    return std::nullopt;
  R.Start = R.Phi->getIncomingValueForBlock(L.Preheader);
  R.Inc = dyn_cast<BinaryOperator>(R.Phi->getIncomingValueForBlock(Latch));
  if (!R.Inc || R.Inc->getOpcode() != Instruction::Add ||
      R.Inc->getOperand(0) != R.Phi)
    return std::nullopt;
  R.Step = dyn_cast<ConstantInt>(R.Inc->getOperand(1));

  R.Cmp = TC->Cmp;
  R.ExitOnTrue = TC->ExitOnTrue;
  Value *Tested = R.Cmp->getOperand(0);
  R.CmpOnInc = Tested == R.Inc;
  R.CmpInLatch = R.Cmp->getParent() == Latch;
  R.Bound = R.Cmp->getOperand(1);
  if (!R.Step || (Tested != R.Phi && Tested != R.Inc) ||
      (!R.CmpInLatch && R.Cmp->getParent() != L.Header) ||
      !isInvariant(R.Start, Nest) || !isInvariant(R.Bound, Nest))
    return std::nullopt;

  // The increment feeds only the phi and the exit test.
  for (User *U : R.Inc->users())
    if (U != R.Phi && U != R.Cmp)
      return std::nullopt;
  return R;
}

/// Does \p V depend on \p Phi, through instructions of \p L?
bool usesValue(Value *V, const PHINode *Phi, const NaturalLoop &L,
               SmallPtrSetImpl<Value *> &Seen) {
  if (V == Phi)
    return true;
  auto *I = dyn_cast<Instruction>(V);
  if (!I || !L.contains(I->getParent()) || isa<PHINode>(I) ||
      !Seen.insert(I).second)
    return false;
  return llvm::any_of(I->operands(),
                      [&](Value *Op) { return usesValue(Op, Phi, L, Seen); });
}

bool usesValue(Value *V, const PHINode *Phi, const NaturalLoop &L) {
  SmallPtrSet<Value *, 8> Seen;
  return usesValue(V, Phi, L, Seen);
}

/// One candidate pair: the outer loop and the loop inside it.
class Interchange {
public:
  Interchange(const NaturalLoop &Outer, const NaturalLoop &Inner,
              const InductionVariables &IV, const Dependences &Deps)
      : Outer(Outer), Inner(Inner), IV(IV), Deps(Deps) {}

  bool run();

private:
  bool isPerfectNest();
  bool isLegal() const;
  int profit() const;
  void transform();

  const NaturalLoop &Outer, &Inner;
  const InductionVariables &IV;
  const Dependences &Deps;
  LoopIV O, I;
};

/// Section 6: nothing between the loops but their IVs.
bool Interchange::isPerfectNest() {
  std::optional<LoopIV> MO = matchIV(Outer, Outer, IV);
  std::optional<LoopIV> MI = matchIV(Inner, Outer, IV);
  if (!MO || !MI)
    return false;
  O = *MO;
  I = *MI;
  if (O.Phi->getType() != I.Phi->getType() || O.CmpOnInc != I.CmpOnInc ||
      O.CmpInLatch != I.CmpInLatch || !Inner.Preheader ||
      !Outer.contains(Inner.Preheader))
    return false;

  // The outer loop's own blocks hold only its IV and branches.
  for (BasicBlock *BB : Outer.Blocks) {
    if (Inner.contains(BB))
      continue;
    for (Instruction &Inst : *BB)
      if (&Inst != O.Phi && &Inst != O.Inc && &Inst != O.Cmp &&
          !isa<CondBrInst, UncondBrInst>(Inst))
        return false;
  }

  // The outer IV is used only by its own increment and test, and inside
  // the inner loop; the inner loop's values do not leave it.
  for (User *U : O.Phi->users())
    if (U != O.Inc && U != O.Cmp &&
        !Inner.contains(cast<Instruction>(U)->getParent()))
      return false;
  for (BasicBlock *BB : Inner.Blocks)
    for (Instruction &Inst : *BB) {
      if (Inst.mayReadOrWriteMemory()) {
        auto *LI = dyn_cast<LoadInst>(&Inst);
        auto *SI = dyn_cast<StoreInst>(&Inst);
        if (!(LI && LI->isSimple()) && !(SI && SI->isSimple()))
          return false;
      }
      for (User *U : Inst.users())
        if (!Inner.contains(cast<Instruction>(U)->getParent()))
          return false;
    }
  return true;
}

/// Section 2: every dependence stays lexicographically positive.
bool Interchange::isLegal() const {
  for (const Dependence &D : Deps.dependences()) {
    auto It = llvm::find(D.Loops, &Outer);
    if (It == D.Loops.end() || It + 1 == D.Loops.end() || It[1] != &Inner)
      continue;
    if (D.Confused) {
      LLVM_DEBUG(dbgs() << "  illegal: a confused dependence\n");
      return false;
    }
    unsigned L = It - D.Loops.begin();
    SmallVector<char, 4> Dirs;
    for (const DirectionEntry &E : D.Vector)
      Dirs.push_back(E.Dir);
    std::swap(Dirs[L], Dirs[L + 1]);
    auto Lead = llvm::find_if(Dirs, [](char C) { return C != '='; });
    if (Lead != Dirs.end() && *Lead != '<') {
      LLVM_DEBUG(dbgs() << "  illegal: a vector would start with '" << *Lead
                        << "'\n");
      return false;
    }
  }
  return true;
}

/// Section 3: how many more accesses are stride 1 after interchange.
int Interchange::profit() const {
  int Profit = 0;
  for (BasicBlock *BB : Inner.Blocks)
    for (Instruction &Inst : *BB) {
      auto *GEP = dyn_cast_or_null<GetElementPtrInst>(
          getLoadStorePointerOperand(&Inst));
      if (!GEP || GEP->getNumIndices() == 0)
        continue;
      Value *Last = *(GEP->idx_end() - 1);
      bool UsesOuter = usesValue(Last, O.Phi, Inner);
      bool UsesInner = usesValue(Last, I.Phi, Inner);
      if (UsesOuter && !UsesInner)
        ++Profit;
      else if (UsesInner && !UsesOuter)
        --Profit;
    }
  return Profit;
}

/// Section 4: each loop takes the other's start, step and exit test; the
/// body's uses of the two IVs are swapped.
void Interchange::transform() {
  O.Phi->setIncomingValueForBlock(Outer.Preheader, I.Start);
  I.Phi->setIncomingValueForBlock(Inner.Preheader, O.Start);
  O.Inc->setOperand(1, I.Step);
  I.Inc->setOperand(1, O.Step);
  // nuw/nsw held for the old ranges; the new ones are not checked.
  O.Inc->dropPoisonGeneratingFlags();
  I.Inc->dropPoisonGeneratingFlags();

  // A test that leaves on true takes the other loop's predicate as it is;
  // one that leaves on false takes it inverted.
  CmpInst::Predicate PO = O.Cmp->getPredicate(), PI = I.Cmp->getPredicate();
  bool SamePolarity = O.ExitOnTrue == I.ExitOnTrue;
  O.Cmp->setPredicate(SamePolarity ? PI : CmpInst::getInversePredicate(PI));
  I.Cmp->setPredicate(SamePolarity ? PO : CmpInst::getInversePredicate(PO));
  Value *BO = O.Bound;
  O.Cmp->setOperand(1, I.Bound);
  I.Cmp->setOperand(1, BO);

  // Collect first, then rewrite, so no use is swapped twice.
  SmallVector<Use *, 8> OuterUses, InnerUses;
  for (Use &U : O.Phi->uses())
    if (Inner.contains(cast<Instruction>(U.getUser())->getParent()))
      OuterUses.push_back(&U);
  for (Use &U : I.Phi->uses())
    if (U.getUser() != I.Inc && U.getUser() != I.Cmp)
      InnerUses.push_back(&U);
  for (Use *U : OuterUses)
    U->set(I.Phi);
  for (Use *U : InnerUses)
    U->set(O.Phi);

  // The names follow the roles: the outer phi now counts what %i counted.
  auto SwapNames = [](Value *A, Value *B) {
    std::string NA = A->getName().str(), NB = B->getName().str();
    A->setName("");
    B->setName(NA);
    A->setName(NB);
  };
  SwapNames(O.Phi, I.Phi);
  SwapNames(O.Inc, I.Inc);
  SwapNames(O.Cmp, I.Cmp);
}

bool Interchange::run() {
  LLVM_DEBUG(dbgs() << "interchange-loops: %" << Outer.Header->getName()
                    << " and %" << Inner.Header->getName() << '\n');
  if (!isPerfectNest()) {
    LLVM_DEBUG(dbgs() << "  not a perfect, rectangular nest\n");
    return false;
  }
  if (!isLegal())
    return false;
  int Profit = profit();
  if (Profit <= 0) {
    LLVM_DEBUG(dbgs() << "  not profitable: " << Profit << '\n');
    return false;
  }
  LLVM_DEBUG(dbgs() << "  interchanged, profit " << Profit << '\n');
  transform();
  return true;
}

} // namespace

PreservedAnalyses LoopInterchangePass::run(Function &F,
                                           FunctionAnalysisManager &FAM) {
  const NaturalLoops &NL = FAM.getResult<NaturalLoopsAnalysis>(F);
  const InductionVariables &IV = FAM.getResult<InductionVariablesAnalysis>(F);
  const Dependences &Deps = FAM.getResult<DependencesAnalysis>(F);

  // Candidate pairs: a loop with exactly one loop inside it, which has none.
  // Two pairs never share a loop, so the analyses, computed once, stay
  // right for every pair still to be done.
  ArrayRef<NaturalLoop> Loops = NL.loops();
  SmallVector<unsigned, 8> Children(Loops.size(), 0);
  for (const NaturalLoop &L : Loops)
    if (L.Parent >= 0)
      ++Children[L.Parent];
  bool Changed = false;
  for (const NaturalLoop &Inner : Loops) {
    if (Inner.Parent < 0 || Children[&Inner - Loops.begin()] != 0 ||
        Children[Inner.Parent] != 1)
      continue;
    Changed |= Interchange(Loops[Inner.Parent], Inner, IV, Deps).run();
  }
  if (!Changed)
    return PreservedAnalyses::all();
  assert(!verifyFunction(F, &errs()) && "interchange-loops broke the IR");
  return PreservedAnalyses::none();
}

} // namespace compalgo
