//===- ValueRanges.cpp - Integer ranges by abstract interpretation --------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The explanation is in include/CompAlgo/Sparse/Analysis/ValueRanges.h; the
// section numbers below refer to it.
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Sparse/Analysis/ValueRanges.h"
#include "llvm/ADT/PostOrderIterator.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/Support/raw_ostream.h"
#include <algorithm>
#include <optional>

using namespace llvm;

namespace compalgo {

namespace {

/// Wide enough for any sum or product of two 64-bit bounds.
using Wide = __int128;

constexpr unsigned MaxNarrowingRounds = 4;
/// Section 4: a phi is widened from its third change on.
constexpr unsigned WidenAfter = 2;

bool isTracked(const Type *Ty) {
  return Ty->isIntegerTy() && Ty->getIntegerBitWidth() <= 64;
}

/// [Lo, Hi] if it fits \p Ty, else the full range: the value wrapped.
Range clampTo(Type *Ty, Wide Lo, Wide Hi) {
  Range Full = Range::full(Ty);
  if (Lo < Full.Lo || Hi > Full.Hi)
    return Full;
  return Range::of(int64_t(Lo), int64_t(Hi));
}

/// The icmp \p P on values in \p A and \p B: true, false, or either.
std::optional<bool> decide(CmpInst::Predicate P, Range A, Range B) {
  // Unsigned compares of non-negative values are the signed ones.
  if (ICmpInst::isUnsigned(P)) {
    if (A.Lo < 0 || B.Lo < 0)
      return std::nullopt;
    P = ICmpInst::getSignedPredicate(P);
  }
  switch (P) {
  case CmpInst::ICMP_EQ:
    if (A.isSingle() && A == B)
      return true;
    if (A.Hi < B.Lo || B.Hi < A.Lo)
      return false;
    return std::nullopt;
  case CmpInst::ICMP_NE:
    if (std::optional<bool> Eq = decide(CmpInst::ICMP_EQ, A, B))
      return !*Eq;
    return std::nullopt;
  case CmpInst::ICMP_SLT:
    if (A.Hi < B.Lo)
      return true;
    if (A.Lo >= B.Hi)
      return false;
    return std::nullopt;
  case CmpInst::ICMP_SLE:
    if (A.Hi <= B.Lo)
      return true;
    if (A.Lo > B.Hi)
      return false;
    return std::nullopt;
  case CmpInst::ICMP_SGT:
    return decide(CmpInst::ICMP_SLT, B, A);
  case CmpInst::ICMP_SGE:
    return decide(CmpInst::ICMP_SLE, B, A);
  default:
    return std::nullopt;
  }
}

/// Section 2: the binary operators.
Range binary(const BinaryOperator &BO, Range A, Range B) {
  Type *Ty = BO.getType();
  Range Full = Range::full(Ty);
  std::optional<int64_t> K;
  if (B.isSingle())
    K = B.Lo;
  switch (BO.getOpcode()) {
  case Instruction::Add:
    return clampTo(Ty, Wide(A.Lo) + B.Lo, Wide(A.Hi) + B.Hi);
  case Instruction::Sub:
    return clampTo(Ty, Wide(A.Lo) - B.Hi, Wide(A.Hi) - B.Lo);
  case Instruction::Mul: {
    Wide C[] = {Wide(A.Lo) * B.Lo, Wide(A.Lo) * B.Hi, Wide(A.Hi) * B.Lo,
                Wide(A.Hi) * B.Hi};
    return clampTo(Ty, *std::min_element(C, C + 4),
                   *std::max_element(C, C + 4));
  }
  case Instruction::And:
    if (A.Lo >= 0 && B.Lo >= 0)
      return Range::of(0, std::min(A.Hi, B.Hi));
    if (A.Lo >= 0)
      return Range::of(0, A.Hi);
    if (B.Lo >= 0)
      return Range::of(0, B.Hi);
    return Full;
  case Instruction::Or:
  case Instruction::Xor:
    if (A.Lo >= 0 && B.Lo >= 0) {
      // No bit above the highest bit of either operand.
      uint64_t Max = std::max(A.Hi, B.Hi), Mask = 0;
      while (Mask < Max)
        Mask = Mask * 2 + 1;
      return clampTo(Ty, 0, Mask);
    }
    return Full;
  case Instruction::Shl:
    if (K && *K >= 0 && *K < 63)
      return clampTo(Ty, Wide(A.Lo) << *K, Wide(A.Hi) << *K);
    return Full;
  case Instruction::AShr:
  case Instruction::LShr:
    if (K && *K >= 0 && *K < 64 &&
        (BO.getOpcode() == Instruction::AShr || A.Lo >= 0))
      return Range::of(A.Lo >> *K, A.Hi >> *K);
    return Full;
  case Instruction::SDiv:
  case Instruction::UDiv:
    if (K && *K != 0 &&
        (BO.getOpcode() == Instruction::SDiv || (A.Lo >= 0 && *K > 0))) {
      Wide X = Wide(A.Lo) / *K, Y = Wide(A.Hi) / *K;
      return clampTo(Ty, std::min(X, Y), std::max(X, Y));
    }
    return Full;
  case Instruction::SRem:
  case Instruction::URem: {
    if (!K || *K == 0 ||
        (BO.getOpcode() == Instruction::URem && (A.Lo < 0 || *K < 0)))
      return Full;
    int64_t M = *K > 0 ? *K - 1 : -(*K + 1); // |c| - 1.
    if (A.Lo >= 0)
      return Range::of(0, std::min(A.Hi, M));
    if (A.Hi <= 0)
      return Range::of(std::max(A.Lo, -M), 0);
    return Range::of(-M, M);
  }
  default:
    return Full;
  }
}

} // namespace

std::optional<bool> decideCompare(CmpInst::Predicate Pred, Range A, Range B) {
  return decide(Pred, A, B);
}

//===----------------------------------------------------------------------===//
// The lattice (section 1)
//===----------------------------------------------------------------------===//

Range Range::full(Type *Ty) {
  unsigned W = Ty->getIntegerBitWidth();
  if (W == 1)
    return of(0, 1);
  if (W == 64)
    return of(INT64_MIN, INT64_MAX);
  return of(-(int64_t(1) << (W - 1)), (int64_t(1) << (W - 1)) - 1);
}

Range Range::join(const Range &O) const {
  if (Empty)
    return O;
  if (O.Empty)
    return *this;
  return of(std::min(Lo, O.Lo), std::max(Hi, O.Hi));
}

Range Range::intersect(const Range &O) const {
  if (Empty || O.Empty)
    return {};
  int64_t L = std::max(Lo, O.Lo), H = std::min(Hi, O.Hi);
  return L > H ? Range() : of(L, H);
}

//===----------------------------------------------------------------------===//
// Values and conditions (section 3)
//===----------------------------------------------------------------------===//

Range ValueRanges::get(const Value *V) const {
  Type *Ty = V->getType();
  if (auto *C = dyn_cast<ConstantInt>(V)) {
    int64_t X =
        Ty->isIntegerTy(1) ? int64_t(C->getZExtValue()) : C->getSExtValue();
    return Range::of(X, X);
  }
  if (isa<Instruction>(V))
    return State.lookup(V); // Empty until evaluated.
  return Range::full(Ty);   // Arguments, undef, other constants.
}

/// The range \p R of \p V narrowed by the branch from \p P to \p S, if
/// that branch compares V.
static Range applyEdge(const ValueRanges &VR, Value *V, Range R,
                       const BasicBlock *P, const BasicBlock *S) {
  auto *Br = dyn_cast<CondBrInst>(P->getTerminator());
  if (!Br || Br->getSuccessor(0) == Br->getSuccessor(1))
    return R;
  // The branch condition itself: true on one edge, false on the other.
  if (Br->getCondition() == V) {
    int64_t B = Br->getSuccessor(0) == S;
    return R.intersect(Range::of(B, B));
  }
  auto *Cmp = dyn_cast<ICmpInst>(Br->getCondition());
  if (!Cmp)
    return R;
  CmpInst::Predicate Pred = Br->getSuccessor(0) == S
                                ? Cmp->getPredicate()
                                : Cmp->getInversePredicate();
  Value *X;
  if (Cmp->getOperand(0) == V) {
    X = Cmp->getOperand(1);
  } else if (Cmp->getOperand(1) == V) {
    X = Cmp->getOperand(0);
    Pred = CmpInst::getSwappedPredicate(Pred);
  } else {
    return R;
  }
  Range XR = VR.get(X);
  if (XR.Empty || R.Empty || V->getType()->isIntegerTy(1))
    return R;
  Range Full = Range::full(V->getType());
  if (ICmpInst::isUnsigned(Pred)) {
    // V <u X with X >= 0: V is in [0, X - 1]; the others need V >= 0.
    bool LessThan = Pred == CmpInst::ICMP_ULT || Pred == CmpInst::ICMP_ULE;
    if (XR.Lo < 0 || (!LessThan && R.Lo < 0))
      return R;
    if (LessThan)
      Full.Lo = 0;
    Pred = ICmpInst::getSignedPredicate(Pred);
  }
  Wide Lo = Full.Lo, Hi = Full.Hi;
  switch (Pred) {
  case CmpInst::ICMP_SLT:
    Hi = Wide(XR.Hi) - 1;
    break;
  case CmpInst::ICMP_SLE:
    Hi = XR.Hi;
    break;
  case CmpInst::ICMP_SGT:
    Lo = Wide(XR.Lo) + 1;
    break;
  case CmpInst::ICMP_SGE:
    Lo = XR.Lo;
    break;
  case CmpInst::ICMP_EQ:
    Lo = XR.Lo;
    Hi = XR.Hi;
    break;
  case CmpInst::ICMP_NE:
    // Only a value at an end of R can be cut off.
    if (XR.isSingle() && R.Lo == XR.Lo)
      Lo = Wide(R.Lo) + 1;
    else if (XR.isSingle() && R.Hi == XR.Lo)
      Hi = Wide(R.Hi) - 1;
    break;
  default:
    return R;
  }
  if (Lo > Hi)
    return {}; // The edge cannot be taken with these values.
  return R.intersect(Range::of(int64_t(std::max<Wide>(Lo, Full.Lo)),
                               int64_t(std::min<Wide>(Hi, Full.Hi))));
}

/// Section 3: the edge From -> To (if From is given), then the edges into
/// the single-predecessor blocks above.
Range ValueRanges::refine(Value *V, Range R, const BasicBlock *From,
                          const BasicBlock *To) const {
  const BasicBlock *Cur = To;
  if (From) {
    R = applyEdge(*this, V, R, From, To);
    Cur = From;
  }
  for (unsigned Steps = 0; Steps < 32; ++Steps) {
    const BasicBlock *P = Cur->getSinglePredecessor();
    if (!P)
      break;
    R = applyEdge(*this, V, R, P, Cur);
    Cur = P;
  }
  return R;
}

Range ValueRanges::getAt(Value *V, const Instruction *User) const {
  return refine(V, get(V), nullptr, User->getParent());
}

//===----------------------------------------------------------------------===//
// Transfer functions (section 2) and the solver (sections 4 and 5)
//===----------------------------------------------------------------------===//

Range ValueRanges::evaluate(const Instruction &I) const {
  Type *Ty = I.getType();
  if (auto *Phi = dyn_cast<PHINode>(&I)) {
    Range R;
    for (unsigned K = 0; K < Phi->getNumIncomingValues(); ++K) {
      BasicBlock *In = Phi->getIncomingBlock(K);
      if (ExecutableEdges.contains({In, Phi->getParent()}))
        R = R.join(refine(Phi->getIncomingValue(K),
                          get(Phi->getIncomingValue(K)), In, Phi->getParent()));
    }
    return R;
  }
  if (!isa<BinaryOperator>(I) && !isa<ICmpInst>(I) && !isa<CastInst>(I) &&
      !isa<SelectInst>(I))
    return Range::full(Ty); // Loads, calls, ...

  // The operands, as seen here; not known yet: not known either.
  SmallVector<Range, 3> Ops;
  for (Value *Op : I.operands()) {
    if (!isTracked(Op->getType()))
      return Range::full(Ty);
    Ops.push_back(getAt(Op, &I));
    if (Ops.back().Empty)
      return {};
  }
  if (auto *BO = dyn_cast<BinaryOperator>(&I))
    return binary(*BO, Ops[0], Ops[1]);
  if (auto *Cmp = dyn_cast<ICmpInst>(&I)) {
    if (Cmp->getOperand(0)->getType()->isIntegerTy(1) && Cmp->isSigned())
      return Range::full(Ty); // i1 is [0, 1] here, -1 to a signed compare.
    if (std::optional<bool> D = decide(Cmp->getPredicate(), Ops[0], Ops[1]))
      return Range::of(*D, *D);
    return Range::full(Ty);
  }
  if (isa<SelectInst>(I)) {
    if (Ops[0].isSingle())
      return Ops[0].Lo ? Ops[1] : Ops[2];
    return Ops[1].join(Ops[2]);
  }
  Type *SrcTy = I.getOperand(0)->getType();
  switch (I.getOpcode()) {
  case Instruction::SExt:
    if (SrcTy->isIntegerTy(1))
      return Range::of(-Ops[0].Hi, -Ops[0].Lo); // true is -1.
    return Ops[0];
  case Instruction::ZExt:
    if (Ops[0].Lo >= 0)
      return Ops[0];
    return clampTo(Ty, 0, (Wide(1) << SrcTy->getIntegerBitWidth()) - 1);
  case Instruction::Trunc:
    return clampTo(Ty, Ops[0].Lo, Ops[0].Hi);
  default:
    return Range::full(Ty);
  }
}

bool ValueRanges::round(bool Narrowing) {
  bool Changed = false;
  ReversePostOrderTraversal<Function *> RPOT(&F);
  for (BasicBlock *BB : RPOT) {
    if (!Executable.contains(BB))
      continue;
    for (Instruction &I : *BB) {
      if (I.isTerminator()) {
        // As in SCCP: only the edges the condition allows.
        SmallVector<BasicBlock *, 2> Succs(successors(BB));
        if (auto *Br = dyn_cast<CondBrInst>(&I)) {
          Range C = getAt(Br->getCondition(), &I);
          if (C.Empty)
            Succs.clear(); // Not decided yet.
          else if (C.isSingle())
            Succs = {Br->getSuccessor(C.Lo ? 0 : 1)};
        }
        for (BasicBlock *S : Succs)
          if (ExecutableEdges.insert({BB, S}).second) {
            Executable.insert(S);
            Changed = true;
          }
        continue;
      }
      if (!isTracked(I.getType()))
        continue;
      Range New = evaluate(I);
      Range &Old = State[&I];
      if (Narrowing) {
        // Section 4: only shrink.
        New = New.intersect(Old);
      } else {
        New = Old.join(New);
        if (isa<PHINode>(I) && !Old.Empty && Changes[&I] >= WidenAfter) {
          Range Full = Range::full(I.getType());
          if (New.Lo < Old.Lo)
            New.Lo = Full.Lo;
          if (New.Hi > Old.Hi)
            New.Hi = Full.Hi;
        }
      }
      if (New != Old) {
        Old = New;
        ++Changes[&I];
        Changed = true;
      }
    }
  }
  return Changed;
}

ValueRanges::ValueRanges(Function &F) : F(F) {
  Executable.insert(&F.getEntryBlock());
  while (round(/*Narrowing=*/false))
    ;
  for (unsigned K = 0; K < MaxNarrowingRounds; ++K)
    if (!round(/*Narrowing=*/true))
      break;
}

//===----------------------------------------------------------------------===//
// Printing
//===----------------------------------------------------------------------===//

static void printRange(raw_ostream &OS, const Range &R, Type *Ty) {
  if (R.Empty)
    OS << "empty";
  else if (Ty->isIntegerTy(1) && R.isSingle())
    OS << (R.Lo ? "true" : "false");
  else if (R == Range::full(Ty))
    OS << "full";
  else
    OS << '[' << R.Lo << ", " << R.Hi << ']';
}

void ValueRanges::print(raw_ostream &OS) const {
  for (const BasicBlock &BB : F) {
    if (!isExecutable(&BB)) {
      OS << "  ";
      BB.printAsOperand(OS, /*PrintType=*/false);
      OS << ": never executed\n";
      continue;
    }
    for (const Instruction &I : BB) {
      if (!isTracked(I.getType()))
        continue;
      OS << "  ";
      I.printAsOperand(OS, /*PrintType=*/false);
      OS << ": ";
      printRange(OS, get(&I), I.getType());
      OS << '\n';
    }
  }
}

AnalysisKey ValueRangesAnalysis::Key;

ValueRanges ValueRangesAnalysis::run(Function &F, FunctionAnalysisManager &) {
  return ValueRanges(F);
}

PreservedAnalyses ValueRangesPrinterPass::run(Function &F,
                                              FunctionAnalysisManager &FAM) {
  if (F.isDeclaration())
    return PreservedAnalyses::all();
  OS << "Value ranges for function '" << F.getName() << "':\n";
  FAM.getResult<ValueRangesAnalysis>(F).print(OS);
  return PreservedAnalyses::all();
}

} // namespace compalgo
