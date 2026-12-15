//===- StrengthReduction.cpp - Strength reduction and LFTR ----------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Strength reduction and linear function test replacement. The explanation
// is in include/CompAlgo/Loops/Transforms/StrengthReduction.h; the section
// numbers below refer to it.
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes=strength-reduction -S test.ll
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Loops/Transforms/StrengthReduction.h"
#include "CompAlgo/Essentials/Analysis/NaturalLoops.h"
#include "CompAlgo/Loops/Analysis/InductionVariables.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Instructions.h"
#include <cstdlib>
#include <vector>

#ifndef NDEBUG
#include "llvm/Analysis/LoopInfo.h"
#include "llvm/Analysis/ScalarEvolution.h"
#include "llvm/Analysis/ScalarEvolutionExpressions.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Support/raw_ostream.h"
#endif

using namespace llvm;

namespace compalgo {

namespace {

/// One multiplication to reduce (section 1).
struct Reduction {
  const NaturalLoop *Loop;
  Instruction *Old; // The mul or shl; deleted once reduced.
  Recurrence Rec;   // What it computes.
  PHINode *New = nullptr;
};

/// \p C as a constant of type \p Ty, wrapping around like the IR does.
Constant *constantOf(Type *Ty, int64_t C) {
  return ConstantInt::get(Ty, APInt(Ty->getIntegerBitWidth(), C,
                                    /*isSigned=*/true, /*implicitTrunc=*/true));
}

/// Section 2: writes \p E out as IR before \p Before.
Value *expand(const LinearExpr &E, Type *Ty, Instruction *Before) {
  IRBuilder<> B(Before);
  Value *Sum = nullptr;
  for (auto &[V, C] : E.Terms) {
    Value *Term = C == 1 ? V : B.CreateMul(V, constantOf(Ty, C));
    Sum = Sum ? B.CreateAdd(Sum, Term) : Term;
  }
  if (!Sum)
    return constantOf(Ty, E.Const);
  return E.Const ? B.CreateAdd(Sum, constantOf(Ty, E.Const)) : Sum;
}

/// Section 1: the multiplications worth reducing, found before anything
/// changes.
std::vector<Reduction> findReductions(const NaturalLoops &NL,
                                      const InductionVariables &IV) {
  std::vector<Reduction> Todo;
  for (const NaturalLoop &L : NL.loops())
    for (Instruction *I : IV.recurrencesOf(L)) {
      const Recurrence &R = *IV.getRecurrence(I);
      bool IsMul = I->getOpcode() == Instruction::Mul ||
                   I->getOpcode() == Instruction::Shl;
      bool HasIVOperand = any_of(I->operands(), [&](Value *Op) {
        return IV.getRecurrence(Op) != nullptr;
      });
      if (!R.IsBasic && IsMul && HasIVOperand)
        Todo.push_back({&L, I, R});
    }
  return Todo;
}

/// Section 1: a new header phi and a latch increment in place of the
/// multiplication.
void reduce(Reduction &Red) {
  const NaturalLoop &L = *Red.Loop;
  Instruction *Old = Red.Old;
  Type *Ty = Old->getType();
  BasicBlock *Latch = L.Latches.front();
  Instruction *PreheaderEnd = L.Preheader->getTerminator();

  Value *Start = expand(Red.Rec.Start, Ty, PreheaderEnd);
  Value *Step = expand(Red.Rec.Step, Ty, PreheaderEnd);
  PHINode *Phi =
      PHINode::Create(Ty, 2, Old->getName() + ".sr", L.Header->begin());
  Instruction *Next =
      BinaryOperator::CreateAdd(Phi, Step, Old->getName() + ".sr.next",
                                Latch->getTerminator()->getIterator());
  Phi->addIncoming(Start, L.Preheader);
  Phi->addIncoming(Next, Latch);

  Old->replaceAllUsesWith(Phi);
  Old->eraseFromParent();
  Red.Old = nullptr;
  Red.New = Phi;
}

/// Section 5: true if the test `R == R.Start + BTC * R.Step` cannot fire
/// before iteration BTC.
bool cannotWrapEarly(const Recurrence &R, const LinearExpr &BTC, Type *Ty) {
  if (!R.Step.isConstant())
    return false;
  int64_t T = R.Step.Const;
  if (T % 2 != 0)
    return true; // An odd step: one-to-one modulo 2^n.
  if (!BTC.isConstant())
    return false;
  int64_t Span;
  if (__builtin_mul_overflow(BTC.Const, T, &Span))
    return false;
  unsigned Bits = Ty->getIntegerBitWidth();
  return Bits > 63 || std::abs(Span) < (int64_t(1) << (Bits - 1));
}

/// Sections 4 and 5: moves \p L's exit test onto a reduced variable and
/// deletes the old one, if that is safe and the old one then dies. Returns
/// true if it did.
bool replaceTest(const NaturalLoop &L, const InductionVariables::TripCount &TC,
                 ArrayRef<Reduction> Reductions, const InductionVariables &IV) {
  if (!TC.Condition.empty())
    return false; // The count is not exact.
  ICmpInst *Cmp = TC.Cmp;
  BasicBlock *Latch = L.Latches.front();

  // The old IV: a basic IV's phi P and its increment Inc, one of which
  // the test compares.
  PHINode *P = nullptr;
  for (Value *Op : Cmp->operands()) {
    auto *I = dyn_cast<Instruction>(Op);
    const Recurrence *R = I ? IV.getRecurrence(I) : nullptr;
    if (!R)
      continue;
    if (auto *Phi = dyn_cast<PHINode>(I); Phi && R->IsBasic)
      P = Phi;
    for (Value *IOp : I->operands())
      if (auto *Phi = dyn_cast<PHINode>(IOp))
        if (const Recurrence *PR = IV.getRecurrence(Phi);
            PR && PR->IsBasic && Phi->getIncomingValueForBlock(Latch) == I)
          P = Phi;
  }
  if (!P)
    return false;
  auto *Inc = dyn_cast<Instruction>(P->getIncomingValueForBlock(Latch));
  if (!Inc)
    return false;
  // It must die once the test no longer uses it.
  auto OnlyUsedBy = [&](Instruction *I, Instruction *A, Instruction *B) {
    return all_of(I->users(), [&](User *U) { return U == A || U == B; });
  };
  if (!OnlyUsedBy(P, Inc, Cmp) || !OnlyUsedBy(Inc, P, Cmp))
    return false;

  // A reduced variable of this loop that cannot wrap early.
  const Reduction *Use = nullptr;
  for (const Reduction &Red : Reductions)
    if (Red.Loop == &L && Red.New &&
        cannotWrapEarly(Red.Rec, TC.Count, Red.New->getType())) {
      Use = &Red;
      break;
    }
  if (!Use)
    return false;

  // The new test: leave when R reaches its value on iteration BTC.
  Type *Ty = Use->New->getType();
  LinearExpr Final = Use->Rec.Start + TC.Count.scaled(Use->Rec.Step.Const);
  Value *Limit = expand(Final, Ty, L.Preheader->getTerminator());
  auto *NewCmp = new ICmpInst(
      Cmp->getIterator(), TC.ExitOnTrue ? CmpInst::ICMP_EQ : CmpInst::ICMP_NE,
      Use->New, Limit);
  NewCmp->takeName(Cmp);
  Cmp->replaceAllUsesWith(NewCmp);
  Cmp->eraseFromParent();

  // The old IV is now a dead cycle.
  P->dropAllReferences();
  Inc->dropAllReferences();
  P->eraseFromParent();
  Inc->eraseFromParent();
  return true;
}

#ifndef NDEBUG
// SCEVUse wraps a SCEV pointer with use-site flags; nodes are compared by
// the pointer.
const SCEV *toSCEV(ScalarEvolution &SE, const LinearExpr &E, Type *Ty) {
  SCEVUse S = SE.getConstant(Ty, E.Const, /*isSigned=*/true);
  for (auto &[V, C] : E.Terms)
    S = SE.getAddExpr(S, SE.getMulExpr(SE.getConstant(Ty, C, /*isSigned=*/true),
                                       SE.getSCEV(V)));
  return S.getPointer();
}

/// Section 7.
void check(Function &F, FunctionAnalysisManager &FAM,
           ArrayRef<Reduction> Reductions,
           ArrayRef<std::pair<BasicBlock *, LinearExpr>> ConstantCounts) {
  FAM.invalidate(F, PreservedAnalyses::none());
  auto &SE = FAM.getResult<ScalarEvolutionAnalysis>(F);
  auto &LI = FAM.getResult<LoopAnalysis>(F);
  for (const Reduction &Red : Reductions) {
    Type *Ty = Red.New->getType();
    Loop *Lp = LI.getLoopFor(Red.Loop->Header);
    const SCEV *Want =
        SE.getAddRecExpr(toSCEV(SE, Red.Rec.Start, Ty),
                         toSCEV(SE, Red.Rec.Step, Ty), Lp, SCEV::FlagNone)
            .getPointer();
    const SCEV *Got = SE.getSCEV(Red.New);
    if (Want != Got) {
      errs() << "strength-reduction: " << *Red.New << "\n  want: " << *Want
             << "\n  got:  " << *Got << '\n';
      llvm_unreachable("a new induction variable computes the wrong values");
    }
  }
  for (auto &[Header, Count] : ConstantCounts) {
    const SCEV *BTC = SE.getBackedgeTakenCount(LI.getLoopFor(Header));
    auto *C = dyn_cast<SCEVConstant>(BTC);
    if (!C || C->getAPInt().getSExtValue() != Count.Const) {
      errs() << "strength-reduction: loop " << Header->getName()
             << " now has backedge-taken count " << *BTC << ", not "
             << Count.Const << '\n';
      llvm_unreachable("the exit test changed the trip count");
    }
  }
  assert(!verifyFunction(F, &errs()) && "strength reduction broke the IR");
}
#endif

} // namespace

PreservedAnalyses StrengthReductionPass::run(Function &F,
                                             FunctionAnalysisManager &FAM) {
  const NaturalLoops &NL = FAM.getResult<NaturalLoopsAnalysis>(F);
  const InductionVariables &IV = FAM.getResult<InductionVariablesAnalysis>(F);

  std::vector<Reduction> Reductions = findReductions(NL, IV);
  if (Reductions.empty())
    return PreservedAnalyses::all();
  for (Reduction &Red : Reductions)
    reduce(Red);

  // Section 4, loop by loop. IV still describes the old IV and the test,
  // which reduce() did not touch.
  SmallVector<std::pair<BasicBlock *, LinearExpr>, 4> ConstantCounts;
  for (const NaturalLoop &L : NL.loops()) {
    const InductionVariables::TripCount *TC = IV.getTripCount(L);
    if (TC && replaceTest(L, *TC, Reductions, IV) && TC->Count.isConstant())
      ConstantCounts.push_back({L.Header, TC->Count});
  }

#ifndef NDEBUG
  check(F, FAM, Reductions, ConstantCounts);
#endif
  // New instructions, but the same CFG.
  PreservedAnalyses PA;
  PA.preserveSet<CFGAnalyses>();
  return PA;
}

} // namespace compalgo
