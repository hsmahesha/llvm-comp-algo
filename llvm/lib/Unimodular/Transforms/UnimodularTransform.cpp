//===- UnimodularTransform.cpp - Loop nests transformed by a matrix -------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The explanation is in
// include/CompAlgo/Unimodular/Transforms/UnimodularTransform.h; the section
// numbers below refer to it.
//
//   $ opt -load-pass-plugin=CompAlgo.so \
//         -passes='unimodular-transform<1 0;1 1>' -S test.ll
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Unimodular/Transforms/UnimodularTransform.h"
#include "CompAlgo/Essentials/Analysis/NaturalLoops.h"
#include "CompAlgo/Loops/Analysis/InductionVariables.h"
#include "CompAlgo/Unimodular/Analysis/IterationSpace.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/IRBuilder.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Support/Debug.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Transforms/Utils/BasicBlockUtils.h"

using namespace llvm;

#define DEBUG_TYPE "unimodular-transform"

namespace compalgo {

//===----------------------------------------------------------------------===//
// Legality (section 2)
//===----------------------------------------------------------------------===//

namespace {

/// [Lo, Hi], each end possibly infinite (nullopt).
struct Interval {
  std::optional<int64_t> Lo, Hi;

  static Interval of(const DirectionEntry &E) {
    if (E.Distance)
      return {E.Distance, E.Distance};
    switch (E.Dir) {
    case '<':
      return {1, std::nullopt};
    case '=':
      return {0, 0};
    case '>':
      return {std::nullopt, -1};
    default:
      return {std::nullopt, std::nullopt};
    }
  }
  Interval scaled(int64_t C) const {
    auto Mul = [C](std::optional<int64_t> V) -> std::optional<int64_t> {
      return V ? std::optional<int64_t>(*V * C) : std::nullopt;
    };
    if (C == 0)
      return {0, 0};
    if (C > 0)
      return {Mul(Lo), Mul(Hi)};
    return {Mul(Hi), Mul(Lo)}; // A negative factor swaps the ends.
  }
  Interval operator+(const Interval &O) const {
    auto Add = [](std::optional<int64_t> A,
                  std::optional<int64_t> B) -> std::optional<int64_t> {
      return A && B ? std::optional<int64_t>(*A + *B) : std::nullopt;
    };
    return {Add(Lo, O.Lo), Add(Hi, O.Hi)};
  }
};

} // namespace

bool isLegalTransform(const LoopNest &N, const IntMatrix &T) {
  unsigned Depth = T.size();
  for (const auto &D : N.DependenceVectors) {
    bool Positive = false, Unknown = false;
    for (unsigned R = 0; R < Depth && !Positive && !Unknown; ++R) {
      Interval Row{0, 0};
      for (unsigned C = 0; C < Depth; ++C)
        Row = Row + Interval::of(D[C]).scaled(T.at(R, C));
      if (Row.Lo && *Row.Lo >= 1)
        Positive = true; // Surely positive: the source stays first.
      else if (!(Row.Lo == 0 && Row.Hi == 0))
        Unknown = true; // Could be negative.
    }
    if (Unknown) {
      LLVM_DEBUG({
        dbgs() << "  illegal for the dependence vector (";
        for (unsigned C = 0; C < Depth; ++C) {
          dbgs() << (C ? ", " : "");
          if (D[C].Distance)
            dbgs() << *D[C].Distance;
          else
            dbgs() << D[C].Dir;
        }
        dbgs() << ")\n";
      });
      return false;
    }
  }
  return true;
}

//===----------------------------------------------------------------------===//
// The shape (section 5)
//===----------------------------------------------------------------------===//

namespace {

struct NestShape {
  BasicBlock *Preheader = nullptr, *Exit = nullptr;
  /// The IVs' increments and exit tests, and all branches: what the new
  /// nest replaces.
  SmallPtrSet<Instruction *, 16> Machinery;
  /// The innermost body's instructions, in order.
  SmallVector<Instruction *, 16> Body;
};

std::optional<NestShape>
checkShape(const LoopNest &N, const InductionVariables &IV, std::string &Why) {
  NestShape S;
  const NaturalLoop *Outer = N.Loops.front(), *Inner = N.Loops.back();
  S.Preheader = Outer->Preheader;
  if (!S.Preheader || !isa<UncondBrInst>(S.Preheader->getTerminator()) ||
      Outer->Exits.size() != 1 || !Outer->Exits[0]->phis().empty()) {
    Why = "the nest needs a preheader and one exit block without phis";
    return std::nullopt;
  }
  S.Exit = Outer->Exits[0];
  Type *Ty = N.IVs[0]->getType();

  // The IV of each loop: its phi, `add phi, 1` and exit test.
  for (unsigned K = 0; K < N.Loops.size(); ++K) {
    const NaturalLoop *L = N.Loops[K];
    PHINode *Phi = N.IVs[K];
    if (L->Latches.size() != 1 || Phi->getType() != Ty ||
        std::distance(L->Header->phis().begin(), L->Header->phis().end()) !=
            1) {
      Why = "each header needs exactly one phi, the IV, of one type";
      return std::nullopt;
    }
    auto *Inc =
        dyn_cast<BinaryOperator>(Phi->getIncomingValueForBlock(L->Latches[0]));
    ICmpInst *Cmp = IV.getTripCount(*L)->Cmp;
    if (!Inc || Inc->getOpcode() != Instruction::Add ||
        llvm::any_of(Inc->users(),
                     [&](User *U) { return U != Phi && U != Cmp; })) {
      Why = "an IV increment used in the body";
      return std::nullopt;
    }
    S.Machinery.insert({Phi, Inc, Cmp});
    for (BasicBlock *BB : L->Blocks)
      S.Machinery.insert(BB->getTerminator());
  }

  // The innermost loop: a straight line after its header.
  for (BasicBlock *BB : Inner->Blocks) {
    if (BB != Inner->Header && !isa<UncondBrInst>(BB->getTerminator())) {
      Why = "the innermost loop branches inside";
      return std::nullopt;
    }
    for (Instruction &I : *BB)
      if (!S.Machinery.contains(&I)) {
        if (BB == Inner->Header) {
          Why = "the innermost header computes more than its exit test";
          return std::nullopt;
        }
        S.Body.push_back(&I);
      }
  }
  SmallPtrSet<Instruction *, 16> InBody(S.Body.begin(), S.Body.end());
  for (Instruction *I : S.Body)
    for (User *U : I->users())
      if (!InBody.contains(cast<Instruction>(U))) {
        Why = "a value of the body is used outside it";
        return std::nullopt;
      }

  // The outer loops' own blocks: the machinery, and pure bound
  // computations that the body does not use.
  for (BasicBlock *BB : Outer->Blocks) {
    if (Inner->contains(BB))
      continue;
    for (Instruction &I : *BB) {
      if (S.Machinery.contains(&I))
        continue;
      if (I.mayHaveSideEffects() || I.mayReadOrWriteMemory() ||
          llvm::any_of(I.users(), [&](User *U) {
            return InBody.contains(cast<Instruction>(U));
          })) {
        Why = "not a perfect nest: " + std::string(BB->getName());
        return std::nullopt;
      }
    }
  }
  return S;
}

//===----------------------------------------------------------------------===//
// Code generation (section 4)
//===----------------------------------------------------------------------===//

/// Const + sum Vars[m] * Y[m] + sum Coeff * Symbol, as IR.
Value *emitAffine(IRBuilder<> &B, const AffineForm &E, ArrayRef<Value *> Y,
                  Type *Ty) {
  Value *Sum = nullptr;
  auto AddTerm = [&](Value *V, int64_t C) {
    if (C == 0)
      return;
    if (Sum && C == -1) {
      Sum = B.CreateSub(Sum, V);
      return;
    }
    Value *T = C == 1    ? V
               : C == -1 ? B.CreateNeg(V)
                         : B.CreateMul(V, ConstantInt::get(Ty, C));
    Sum = Sum ? B.CreateAdd(Sum, T) : T;
  };
  // Only the outer IVs, Y, can appear in a bound.
  for (unsigned M = 0; M < E.Vars.size(); ++M)
    if (E.Vars[M] != 0)
      AddTerm(Y[M], E.Vars[M]);
  for (auto &[S, C] : E.Symbols)
    AddTerm(B.CreateSExtOrTrunc(S, Ty), C);
  Value *K = ConstantInt::get(Ty, E.Const, /*IsSigned=*/true);
  if (!Sum)
    return K;
  return E.Const ? B.CreateAdd(Sum, K) : Sum;
}

/// floor(A / D) for D > 0: sdiv rounds toward zero, so subtract 1 when the
/// remainder is negative.
Value *floorDiv(IRBuilder<> &B, Value *A, int64_t D) {
  Value *DV = ConstantInt::get(A->getType(), D);
  Value *Q = B.CreateSDiv(A, DV);
  Value *Neg =
      B.CreateICmpSLT(B.CreateSRem(A, DV), ConstantInt::get(A->getType(), 0));
  return B.CreateAdd(Q, B.CreateSExt(Neg, A->getType()));
}

/// The max of the lower bounds (ceil) or the min of the upper ones (floor).
Value *emitBounds(IRBuilder<> &B, ArrayRef<Bound> Bs, bool Lower,
                  ArrayRef<Value *> Y, Type *Ty, const Twine &Name) {
  Value *Result = nullptr;
  for (const Bound &Bd : Bs) {
    Value *V = emitAffine(B, Bd.Expr, Y, Ty);
    if (Bd.Divisor != 1)
      V = Lower ? B.CreateNeg(floorDiv(B, B.CreateNeg(V), Bd.Divisor))
                : floorDiv(B, V, Bd.Divisor);
    Result = !Result ? V
             : Lower ? B.CreateBinaryIntrinsic(Intrinsic::smax, Result, V)
                     : B.CreateBinaryIntrinsic(Intrinsic::smin, Result, V);
  }
  // Name only what was made here, not an outer IV or a symbol.
  if (auto *I = dyn_cast<Instruction>(Result); I && !I->hasName())
    I->setName(Name);
  return Result;
}

} // namespace

bool transformNest(const LoopNest &N, const IntMatrix &T,
                   const InductionVariables &IV, std::string &Why,
                   SmallVectorImpl<BasicBlock *> *NewLatches) {
  std::optional<NestShape> S = checkShape(N, IV, Why);
  if (!S)
    return false;
  unsigned Depth = T.size();
  IntMatrix Inv = T.inverse();

  // Section 3: C x + c >= 0 with x = T^-1 y is (C T^-1) y + c >= 0.
  std::vector<AffineForm> Constraints;
  for (const AffineForm &C : N.Constraints) {
    AffineForm New = C;
    for (unsigned M = 0; M < Depth; ++M) {
      New.Vars[M] = 0;
      for (unsigned K = 0; K < Depth; ++K)
        New.Vars[M] += C.Vars[K] * Inv.at(K, M);
    }
    Constraints.push_back(New);
  }
  LoopBounds Bounds = fourierMotzkin(Constraints, Depth);
  for (unsigned K = 0; K < Depth; ++K)
    if (Bounds.Lower[K].empty() || Bounds.Upper[K].empty()) {
      Why = "a new loop would be unbounded";
      return false;
    }

  // Names: a row of T that picks one old IV keeps its name.
  SmallVector<std::string, 4> Names;
  for (unsigned R = 0; R < Depth; ++R) {
    std::string Name = "y" + std::to_string(R);
    unsigned NonZero = 0, Col = 0;
    for (unsigned C = 0; C < Depth; ++C)
      if (T.at(R, C) != 0)
        ++NonZero, Col = C;
    if (NonZero == 1 && T.at(R, Col) == 1)
      Name = N.Names[Col];
    else if (NonZero == 1 && T.at(R, Col) == -1)
      Name = N.Names[Col] + ".rev";
    Names.push_back(Name);
  }

  // The old nest goes away: free its names for the new one.
  SmallPtrSet<Instruction *, 16> Kept(S->Body.begin(), S->Body.end());
  for (BasicBlock *BB : N.Loops.front()->Blocks) {
    BB->setName("");
    for (Instruction &I : *BB)
      if (!Kept.contains(&I))
        I.setName("");
  }

  // The blocks, in layout order before the exit.
  Function *F = S->Preheader->getParent();
  LLVMContext &Ctx = F->getContext();
  SmallVector<BasicBlock *, 4> Pre(Depth), Header(Depth), Latch(Depth);
  Pre[0] = S->Preheader;
  for (unsigned K = 0; K < Depth; ++K) {
    if (K)
      Pre[K] = BasicBlock::Create(Ctx, Names[K] + ".pre", F, S->Exit);
    Header[K] = BasicBlock::Create(Ctx, Names[K] + ".header", F, S->Exit);
  }
  BasicBlock *Body = BasicBlock::Create(Ctx, "body", F, S->Exit);
  for (unsigned K = Depth; K-- > 0;)
    Latch[K] = BasicBlock::Create(Ctx, Names[K] + ".latch", F, S->Exit);

  // Each level: bounds in its pre block, the IV and `y > upper` in its
  // header, +1 in its latch.
  IRBuilder<> B(*F->getParent());
  Type *Ty = N.IVs[0]->getType();
  SmallVector<Value *, 4> Y;
  for (unsigned K = 0; K < Depth; ++K) {
    if (K == 0)
      B.SetInsertPoint(S->Preheader->getTerminator());
    else
      B.SetInsertPoint(Pre[K]);
    Value *Lo =
        emitBounds(B, Bounds.Lower[K], /*Lower=*/true, Y, Ty, Names[K] + ".lb");
    Value *Hi = emitBounds(B, Bounds.Upper[K], /*Lower=*/false, Y, Ty,
                           Names[K] + ".ub");
    if (K)
      B.CreateBr(Header[K]);
    B.SetInsertPoint(Header[K]);
    PHINode *Phi = B.CreatePHI(Ty, 2, Names[K]);
    Phi->addIncoming(Lo, Pre[K]);
    Value *Done = B.CreateICmpSGT(Phi, Hi, Names[K] + ".done");
    B.CreateCondBr(Done, K == 0 ? S->Exit : Latch[K - 1],
                   K + 1 < Depth ? Pre[K + 1] : Body);
    B.SetInsertPoint(Latch[K]);
    Phi->addIncoming(
        B.CreateAdd(Phi, ConstantInt::get(Ty, 1), Names[K] + ".next"),
        Latch[K]);
    B.CreateBr(Header[K]);
    Y.push_back(Phi);
  }
  S->Preheader->getTerminator()->setSuccessor(0, Header[0]);

  // The body: x = T^-1 y, then the old instructions.
  B.SetInsertPoint(Body);
  SmallVector<Value *, 4> X;
  for (unsigned K = 0; K < Depth; ++K) {
    AffineForm Row(Depth);
    for (unsigned M = 0; M < Depth; ++M)
      Row.Vars[M] = Inv.at(K, M);
    X.push_back(emitAffine(B, Row, Y, Ty));
  }
  Instruction *Br = B.CreateBr(Latch[Depth - 1]);
  for (Instruction *I : S->Body)
    I->moveBefore(Br->getIterator());
  for (unsigned K = 0; K < Depth; ++K)
    N.IVs[K]->replaceAllUsesWith(X[K]);

  // The old nest is dead.
  SmallVector<BasicBlock *, 16> Old(N.Loops.front()->Blocks.begin(),
                                    N.Loops.front()->Blocks.end());
  DeleteDeadBlocks(Old);
  for (unsigned K = 0; K < Depth; ++K)
    if (isa<Instruction>(X[K]) && !isa<PHINode>(X[K]))
      X[K]->setName(N.Names[K]);
  if (NewLatches)
    NewLatches->assign(Latch.begin(), Latch.end());
  return true;
}

PreservedAnalyses UnimodularTransformPass::run(Function &F,
                                               FunctionAnalysisManager &FAM) {
  if (!T.isUnimodular()) {
    errs() << "unimodular-transform: the matrix is not unimodular (det "
           << T.determinant() << ")\n";
    return PreservedAnalyses::all();
  }
  const IterationSpaces &IS = FAM.getResult<IterationSpaceAnalysis>(F);
  const InductionVariables &IV = FAM.getResult<InductionVariablesAnalysis>(F);

  // Nests with different outermost loops share no blocks; a nest whose
  // outer loop holds two inner loops is not perfect and is left alone.
  bool Changed = false;
  for (const LoopNest &N : IS.nests()) {
    if (N.Loops.size() != T.size())
      continue;
    LLVM_DEBUG(dbgs() << "unimodular-transform: nest %"
                      << N.Loops.front()->Header->getName() << '\n');
    if (!isLegalTransform(N, T))
      continue;
    std::string Why;
    if (!transformNest(N, T, IV, Why)) {
      LLVM_DEBUG(dbgs() << "  not transformed: " << Why << '\n');
      continue;
    }
    Changed = true;
  }
  if (!Changed)
    return PreservedAnalyses::all();
  assert(!verifyFunction(F, &errs()) && "unimodular-transform broke the IR");
  return PreservedAnalyses::none();
}

} // namespace compalgo
