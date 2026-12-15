//===- InductionVariables.cpp - Induction variables, a mini-SCEV ----------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Induction variables as add recurrences. The explanation is in
// include/CompAlgo/Loops/Analysis/InductionVariables.h; the section
// numbers below refer to it.
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes='print<induction-vars>' \
//         -disable-output test.ll
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Loops/Analysis/InductionVariables.h"
#include "CompAlgo/Essentials/Analysis/NaturalLoops.h"
#include "CompAlgo/Foundations/Analysis/SCC.h"
#include "llvm/ADT/GraphTraits.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/Support/raw_ostream.h"
#include <cstdlib>
#include <map>
#include <optional>

#ifndef NDEBUG
#include "llvm/Analysis/LoopInfo.h"
#include "llvm/Analysis/ScalarEvolution.h"
#endif

using namespace llvm;

namespace compalgo {

//===----------------------------------------------------------------------===//
// LinearExpr
//===----------------------------------------------------------------------===//

LinearExpr LinearExpr::operator+(const LinearExpr &O) const {
  LinearExpr R = *this;
  R.Const += O.Const;
  for (auto &[V, C] : O.Terms)
    R.Terms[V] += C;
  R.Terms.remove_if([](const auto &T) { return T.second == 0; });
  return R;
}

LinearExpr LinearExpr::operator-(const LinearExpr &O) const {
  return *this + O.scaled(-1);
}

LinearExpr LinearExpr::scaled(int64_t C) const {
  if (C == 0)
    return constant(0);
  LinearExpr R = *this;
  R.Const *= C;
  for (auto &T : R.Terms)
    T.second *= C;
  return R;
}

void LinearExpr::print(raw_ostream &OS) const {
  bool First = true;
  for (auto &[V, C] : Terms) {
    if (!First)
      OS << (C < 0 ? " - " : " + ");
    else if (C < 0)
      OS << '-';
    if (std::abs(C) != 1)
      OS << std::abs(C) << '*';
    V->printAsOperand(OS, /*PrintType=*/false);
    First = false;
  }
  if (First)
    OS << Const;
  else if (Const != 0)
    OS << (Const < 0 ? " - " : " + ") << std::abs(Const);
}

} // namespace compalgo

//===----------------------------------------------------------------------===//
// The SSA graph of a loop, for SCCInfo (section 2)
//===----------------------------------------------------------------------===//

namespace {
/// An instruction of the loop, with an edge to each operand in the loop.
struct SSANode {
  Instruction *I = nullptr;
  SmallVector<SSANode *, 2> Ops;
};
} // namespace

template <> struct llvm::GraphTraits<SSANode *> {
  using NodeRef = SSANode *;
  using ChildIteratorType = SmallVectorImpl<SSANode *>::iterator;
  static NodeRef getEntryNode(SSANode *N) { return N; }
  static ChildIteratorType child_begin(NodeRef N) { return N->Ops.begin(); }
  static ChildIteratorType child_end(NodeRef N) { return N->Ops.end(); }
};

namespace compalgo {

//===----------------------------------------------------------------------===//
// The analysis
//===----------------------------------------------------------------------===//

/// {Start, +, Step}, with Step zero for an invariant (section 3).
struct Affine {
  LinearExpr Start;
  LinearExpr Step;
};

class InductionVariablesBuilder {
public:
  InductionVariablesBuilder(InductionVariables &IV, const NaturalLoops &NL)
      : IV(IV), NL(NL) {}

  void analyzeLoop(const NaturalLoop &L) {
    if (!L.Preheader || L.Latches.size() != 1)
      return; // Section 6.
    Known.clear();
    findBasicIVs(L);
    deriveIVs(L);
    for (BasicBlock *BB : L.Blocks) {
      if (NL.getLoopFor(BB) != &L)
        continue;
      for (Instruction &I : *BB) {
        auto It = Known.find(&I);
        if (It == Known.end() || It->second.Step.isZero())
          continue;
        IV.Recs[&I] = {&L, It->second.Start, It->second.Step,
                       BasicIVs.contains(&I)};
        IV.ByLoop[&L].push_back(&I);
      }
    }
    findTripCount(L);
  }

private:
  static bool isInvariant(const Value *V, const NaturalLoop &L) {
    auto *I = dyn_cast<Instruction>(V);
    return !I || !L.contains(I->getParent());
  }

  /// \p V as an Affine in \p L, if known.
  std::optional<Affine> affineOf(Value *V, const NaturalLoop &L) {
    auto *Ty = dyn_cast<IntegerType>(V->getType());
    if (!Ty || Ty->getBitWidth() > 64)
      return std::nullopt;
    if (auto *C = dyn_cast<ConstantInt>(V))
      return Affine{LinearExpr::constant(C->getSExtValue()), {}};
    if (isInvariant(V, L)) {
      LinearExpr E;
      E.Terms[V] = 1;
      return Affine{E, {}};
    }
    auto It = Known.find(V);
    if (It == Known.end())
      return std::nullopt;
    return It->second;
  }

  /// Section 2: header phis whose SCC is a cycle of adds of invariants.
  void findBasicIVs(const NaturalLoop &L) {
    BasicIVs.clear();
    std::map<Instruction *, SSANode> Nodes; // std::map: stable addresses.
    for (BasicBlock *BB : L.Blocks)
      for (Instruction &I : *BB)
        Nodes[&I].I = &I;
    for (auto &[I, N] : Nodes)
      for (Value *Op : I->operands())
        if (auto *OpI = dyn_cast<Instruction>(Op); OpI && Nodes.count(OpI))
          N.Ops.push_back(&Nodes[OpI]);

    BasicBlock *Latch = L.Latches.front();
    for (PHINode &Phi : L.Header->phis()) {
      std::optional<Affine> Start =
          affineOf(Phi.getIncomingValueForBlock(L.Preheader), L);
      if (!Start || Phi.getNumIncomingValues() != 2)
        continue;
      SSANode *Root = &Nodes[&Phi];
      SCCInfo<SSANode *> Info(Root);
      ArrayRef<SSANode *> Cycle;
      for (const auto &C : Info.sccs())
        if (is_contained(C, Root))
          Cycle = C;
      if (Cycle.size() < 2)
        continue;
      auto InCycle = [&](Value *V) {
        auto *I = dyn_cast<Instruction>(V);
        return I && Nodes.count(I) && is_contained(Cycle, &Nodes[I]);
      };
      // Every other member adds or subtracts an invariant to one member.
      LinearExpr Step;
      bool IsIV = InCycle(Phi.getIncomingValueForBlock(Latch));
      for (SSANode *N : Cycle) {
        if (N == Root || !IsIV)
          continue;
        auto *BO = dyn_cast<BinaryOperator>(N->I);
        unsigned Opc = BO ? BO->getOpcode() : 0;
        if (Opc != Instruction::Add && Opc != Instruction::Sub) {
          IsIV = false;
          break;
        }
        bool In0 = InCycle(BO->getOperand(0)), In1 = InCycle(BO->getOperand(1));
        // Exactly one operand on the cycle; for sub, the first.
        if (In0 == In1 || (Opc == Instruction::Sub && !In0)) {
          IsIV = false;
          break;
        }
        Value *Other = BO->getOperand(In0 ? 1 : 0);
        std::optional<Affine> Inv = affineOf(Other, L);
        if (!isInvariant(Other, L) || !Inv) {
          IsIV = false;
          break;
        }
        Step = Opc == Instruction::Add ? Step + Inv->Start : Step - Inv->Start;
      }
      if (!IsIV || Step.isZero())
        continue;
      Known[&Phi] = {Start->Start, Step};
      BasicIVs.insert(&Phi);
    }
  }

  /// Section 3: the algebra, over the loop's own blocks in reverse
  /// postorder.
  void deriveIVs(const NaturalLoop &L) {
    for (BasicBlock *BB : L.Blocks) {
      if (NL.getLoopFor(BB) != &L)
        continue;
      for (Instruction &I : *BB) {
        auto *BO = dyn_cast<BinaryOperator>(&I);
        if (!BO)
          continue;
        std::optional<Affine> A = affineOf(BO->getOperand(0), L);
        std::optional<Affine> B = affineOf(BO->getOperand(1), L);
        if (!A || !B)
          continue;
        auto IsConstant = [](const Affine &X) {
          return X.Step.isZero() && X.Start.isConstant();
        };
        std::optional<Affine> R;
        switch (BO->getOpcode()) {
        case Instruction::Add:
          R = Affine{A->Start + B->Start, A->Step + B->Step};
          break;
        case Instruction::Sub:
          R = Affine{A->Start - B->Start, A->Step - B->Step};
          break;
        case Instruction::Mul:
          if (IsConstant(*B))
            R = Affine{A->Start.scaled(B->Start.Const),
                       A->Step.scaled(B->Start.Const)};
          else if (IsConstant(*A))
            R = Affine{B->Start.scaled(A->Start.Const),
                       B->Step.scaled(A->Start.Const)};
          break;
        case Instruction::Shl:
          if (IsConstant(*B) && B->Start.Const >= 0 && B->Start.Const < 63) {
            int64_t Factor = int64_t(1) << B->Start.Const;
            R = Affine{A->Start.scaled(Factor), A->Step.scaled(Factor)};
          }
          break;
        default:
          break;
        }
        if (R)
          Known[&I] = *R;
      }
    }
  }

  /// Section 4.
  void findTripCount(const NaturalLoop &L) {
    SmallVector<BasicBlock *, 2> Exiting;
    for (BasicBlock *BB : L.Blocks)
      if (any_of(successors(BB), [&](BasicBlock *S) { return !L.contains(S); }))
        Exiting.push_back(BB);
    if (Exiting.size() != 1)
      return;
    BasicBlock *E = Exiting.front();
    if (E != L.Header && E != L.Latches.front())
      return;
    auto *Br = dyn_cast<CondBrInst>(E->getTerminator());
    auto *Cmp = Br ? dyn_cast<ICmpInst>(Br->getCondition()) : nullptr;
    if (!Cmp)
      return;

    // The predicate on which the branch leaves the loop.
    ExitOnTrue = !L.contains(Br->getSuccessor(0));
    CmpInst::Predicate Leave = L.contains(Br->getSuccessor(0))
                                   ? Cmp->getInversePredicate()
                                   : Cmp->getPredicate();
    std::optional<Affine> R = affineOf(Cmp->getOperand(0), L);
    std::optional<Affine> N = affineOf(Cmp->getOperand(1), L);
    if (!R || !N)
      return;
    if (R->Step.isZero()) {
      std::swap(R, N);
      Leave = CmpInst::getSwappedPredicate(Leave);
    }
    if (R->Step.isZero() || !N->Step.isZero() || !R->Step.isConstant())
      return;
    int64_t T = R->Step.Const;
    const LinearExpr &S = R->Start, &Bound = N->Start;
    if (T != 1 && T != -1)
      return;

    // "Leave when R >= N" with T = +1, or "R <= N" with T = -1.
    bool Up = T == 1;
    bool Signed;
    switch (Leave) {
    case CmpInst::ICMP_EQ:
      record(L, Cmp, Up ? Bound - S : S - Bound, "");
      return;
    case CmpInst::ICMP_SGE:
    case CmpInst::ICMP_UGE:
      if (!Up)
        return;
      Signed = Leave == CmpInst::ICMP_SGE;
      break;
    case CmpInst::ICMP_SLE:
    case CmpInst::ICMP_ULE:
      if (Up)
        return;
      Signed = Leave == CmpInst::ICMP_SLE;
      break;
    default:
      return;
    }
    const LinearExpr &Low = Up ? S : Bound, &High = Up ? Bound : S;
    if (Low.isConstant() && High.isConstant()) {
      if (!Signed && (Low.Const < 0 || High.Const < 0))
        return; // Large unsigned values: keep it simple.
      int64_t K = High.Const > Low.Const ? High.Const - Low.Const : 0;
      record(L, Cmp, LinearExpr::constant(K), "");
      return;
    }
    std::string Cond;
    raw_string_ostream OS(Cond);
    Low.print(OS);
    OS << (Signed ? " <=s " : " <=u ");
    High.print(OS);
    record(L, Cmp, High - Low, Cond);
  }

  void record(const NaturalLoop &L, ICmpInst *Cmp, LinearExpr Count,
              std::string Cond) {
    if (Count.isConstant() && Count.Const < 0)
      return; // It would wrap around: unknown here.
    IV.Counts[&L] = {std::move(Count), std::move(Cond),
                     Cmp->getOperand(0)->getType(), Cmp, ExitOnTrue};
  }

  InductionVariables &IV;
  const NaturalLoops &NL;
  DenseMap<const Value *, Affine> Known; // For the loop being analyzed.
  bool ExitOnTrue = false;               // Of the exit test being analyzed.
  SmallPtrSet<const Value *, 4> BasicIVs;
};

InductionVariables::InductionVariables(Function &F, const NaturalLoops &NL) {
  InductionVariablesBuilder B(*this, NL);
  for (const NaturalLoop &L : NL.loops())
    B.analyzeLoop(L);
}

const Recurrence *InductionVariables::getRecurrence(const Value *V) const {
  auto It = Recs.find(V);
  return It == Recs.end() ? nullptr : &It->second;
}

ArrayRef<Instruction *>
InductionVariables::recurrencesOf(const NaturalLoop &L) const {
  auto It = ByLoop.find(&L);
  if (It == ByLoop.end())
    return {};
  return It->second;
}

const InductionVariables::TripCount *
InductionVariables::getTripCount(const NaturalLoop &L) const {
  auto It = Counts.find(&L);
  return It == Counts.end() ? nullptr : &It->second;
}

void InductionVariables::print(raw_ostream &OS, const NaturalLoops &NL) const {
  for (const NaturalLoop &L : NL.loops()) {
    OS << "  loop ";
    L.Header->printAsOperand(OS, /*PrintType=*/false);
    OS << ":\n";
    for (Instruction *I : recurrencesOf(L)) {
      const Recurrence &R = Recs.at(I);
      OS << "    ";
      I->printAsOperand(OS, /*PrintType=*/false);
      OS << " = {";
      R.Start.print(OS);
      OS << ",+,";
      R.Step.print(OS);
      OS << "}" << (R.IsBasic ? "  basic" : "") << '\n';
    }
    OS << "    backedge-taken count: ";
    if (const TripCount *TC = getTripCount(L)) {
      TC->Count.print(OS);
      if (!TC->Condition.empty())
        OS << "  (if " << TC->Condition << ", else 0)";
    } else {
      OS << "unknown";
    }
    OS << '\n';
  }
}

//===----------------------------------------------------------------------===//
// Self-check against ScalarEvolution (section 5)
//===----------------------------------------------------------------------===//

#ifndef NDEBUG
namespace {

// SCEVUse wraps a SCEV pointer with use-site flags; nodes are compared by
// the pointer.
const SCEV *toSCEV(ScalarEvolution &SE, const LinearExpr &E, Type *Ty) {
  SCEVUse S = SE.getConstant(Ty, E.Const, /*isSigned=*/true);
  for (auto &[V, C] : E.Terms)
    S = SE.getAddExpr(S, SE.getMulExpr(SE.getConstant(Ty, C, /*isSigned=*/true),
                                       SE.getSCEV(V)));
  return S.getPointer();
}

void checkAgainstSCEV(Function &F, FunctionAnalysisManager &FAM,
                      const InductionVariables &IV, const NaturalLoops &NL) {
  auto &SE = FAM.getResult<ScalarEvolutionAnalysis>(F);
  auto &LI = FAM.getResult<LoopAnalysis>(F);
  for (const NaturalLoop &L : NL.loops()) {
    Loop *Lp = LI.getLoopFor(L.Header);
    assert(Lp && Lp->getHeader() == L.Header && "loops disagree");
    for (Instruction *I : IV.recurrencesOf(L)) {
      const Recurrence &R = *IV.getRecurrence(I);
      Type *Ty = I->getType();
      const SCEV *Mine = SE.getAddRecExpr(
          toSCEV(SE, R.Start, Ty), toSCEV(SE, R.Step, Ty), Lp, SCEV::FlagNone);
      const SCEV *Theirs = SE.getSCEV(I);
      if (Mine != Theirs) {
        errs() << "induction-vars: " << *I << "\n  mine:  " << *Mine
               << "\n  SCEV:  " << *Theirs << '\n';
        llvm_unreachable("a recurrence disagrees with ScalarEvolution");
      }
    }
    const InductionVariables::TripCount *TC = IV.getTripCount(L);
    const SCEV *BTC = SE.getBackedgeTakenCount(Lp);
    if (!TC || !TC->Condition.empty() || isa<SCEVCouldNotCompute>(BTC))
      continue;
    const SCEV *Mine = toSCEV(SE, TC->Count, TC->Ty);
    if (Mine != BTC) {
      errs() << "induction-vars: loop " << L.Header->getName()
             << "\n  mine:  " << *Mine << "\n  SCEV:  " << *BTC << '\n';
      llvm_unreachable("a trip count disagrees with ScalarEvolution");
    }
  }
}

} // namespace
#endif

AnalysisKey InductionVariablesAnalysis::Key;

InductionVariables
InductionVariablesAnalysis::run(Function &F, FunctionAnalysisManager &FAM) {
  auto &NL = FAM.getResult<NaturalLoopsAnalysis>(F);
  InductionVariables IV(F, NL);
#ifndef NDEBUG
  checkAgainstSCEV(F, FAM, IV, NL);
#endif
  return IV;
}

PreservedAnalyses
InductionVariablesPrinterPass::run(Function &F, FunctionAnalysisManager &FAM) {
  if (F.isDeclaration())
    return PreservedAnalyses::all();
  auto &NL = FAM.getResult<NaturalLoopsAnalysis>(F);
  auto &IV = FAM.getResult<InductionVariablesAnalysis>(F);
  OS << "Induction variables for function '" << F.getName() << "':\n";
  if (NL.loops().empty())
    OS << "  no loops\n";
  IV.print(OS, NL);
  return PreservedAnalyses::all();
}

} // namespace compalgo
