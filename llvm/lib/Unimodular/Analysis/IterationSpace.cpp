//===- IterationSpace.cpp - Loop nests as integer polyhedra ---------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Affine constraints of loop nests and Fourier-Motzkin elimination. The
// explanation is in include/CompAlgo/Unimodular/Analysis/IterationSpace.h;
// the section numbers below refer to it.
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes='print<iteration-space>' \
//         -disable-output test.ll
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Unimodular/Analysis/IterationSpace.h"
#include "CompAlgo/Essentials/Analysis/NaturalLoops.h"
#include "CompAlgo/Loops/Analysis/InductionVariables.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/Support/raw_ostream.h"
#include <cstdlib>
#include <numeric>

using namespace llvm;

namespace compalgo {

//===----------------------------------------------------------------------===//
// AffineForm
//===----------------------------------------------------------------------===//

AffineForm &AffineForm::add(const AffineForm &O, int64_t Scale) {
  if (Vars.size() < O.Vars.size())
    Vars.resize(O.Vars.size(), 0);
  for (unsigned K = 0; K < O.Vars.size(); ++K)
    Vars[K] += Scale * O.Vars[K];
  Const += Scale * O.Const;
  for (auto &[V, C] : O.Symbols)
    Symbols[V] += Scale * C;
  Symbols.remove_if([](const auto &P) { return P.second == 0; });
  return *this;
}

bool AffineForm::hasVars() const {
  return llvm::any_of(Vars, [](int64_t C) { return C != 0; });
}

bool AffineForm::sameNonConstant(const AffineForm &O) const {
  if (Vars != O.Vars || Symbols.size() != O.Symbols.size())
    return false;
  for (auto &[V, C] : Symbols)
    if (O.Symbols.lookup(V) != C)
      return false;
  return true;
}

void AffineForm::print(raw_ostream &OS, ArrayRef<std::string> Names) const {
  bool First = true;
  auto Term = [&](int64_t C, auto PrintName) {
    if (C == 0)
      return;
    if (First)
      OS << (C < 0 ? "-" : "");
    else
      OS << (C < 0 ? " - " : " + ");
    if (std::abs(C) != 1)
      OS << std::abs(C) << '*';
    PrintName();
    First = false;
  };
  for (unsigned K = 0; K < Vars.size(); ++K)
    Term(Vars[K], [&] { OS << '%' << Names[K]; });
  for (auto &[V, C] : Symbols)
    Term(C, [&, V = V] { V->printAsOperand(OS, /*PrintType=*/false); });
  if (First)
    OS << Const;
  else if (Const != 0)
    OS << (Const < 0 ? " - " : " + ") << std::abs(Const);
}

namespace {

/// Section 1: prints `C >= 0` as "P <= Q" (P the IVs with negative
/// coefficients), or as "Q >= 0" when there are none.
void printConstraint(raw_ostream &OS, const AffineForm &C,
                     ArrayRef<std::string> Names) {
  AffineForm P(C.Vars.size()), Q = C;
  for (unsigned K = 0; K < C.Vars.size(); ++K)
    if (C.Vars[K] < 0) {
      P.Vars[K] = -C.Vars[K];
      Q.Vars[K] = 0;
    }
  if (!P.hasVars()) {
    // "%i - 1 >= 0" reads better as "%i >= 1".
    int64_t C = Q.Const;
    Q.Const = 0;
    if (!Q.hasVars() && Q.Symbols.empty())
      Q.Const = C, C = 0;
    Q.print(OS, Names);
    OS << " >= " << -C;
    return;
  }
  P.print(OS, Names);
  OS << " <= ";
  Q.print(OS, Names);
}

int64_t floorDiv(int64_t A, int64_t B) {
  int64_t Q = A / B;
  return (A % B != 0 && ((A < 0) != (B < 0))) ? Q - 1 : Q;
}

/// Divides by the gcd of the IV and symbol coefficients. For integer
/// points, sum(g a x) + C >= 0 is sum(a x) + floor(C / g) >= 0.
void normalize(AffineForm &F) {
  int64_t G = 0;
  for (int64_t C : F.Vars)
    G = std::gcd(G, std::abs(C));
  for (auto &[V, C] : F.Symbols)
    G = std::gcd(G, std::abs(C));
  if (G <= 1)
    return;
  for (int64_t &C : F.Vars)
    C /= G;
  for (auto &[V, C] : F.Symbols)
    C /= G;
  F.Const = floorDiv(F.Const, G);
}

/// Drops constraints that always hold and keeps, among constraints that
/// differ only in the constant, the tightest (smallest constant).
std::vector<AffineForm> simplify(std::vector<AffineForm> Cs) {
  std::vector<AffineForm> Out;
  for (AffineForm &C : Cs) {
    normalize(C);
    if (!C.hasVars() && C.Symbols.empty() && C.Const >= 0)
      continue;
    auto It = llvm::find_if(
        Out, [&](const AffineForm &O) { return O.sameNonConstant(C); });
    if (It == Out.end())
      Out.push_back(C);
    else
      It->Const = std::min(It->Const, C.Const);
  }
  return Out;
}

} // namespace

//===----------------------------------------------------------------------===//
// Fourier-Motzkin (section 3)
//===----------------------------------------------------------------------===//

LoopBounds fourierMotzkin(std::vector<AffineForm> Constraints, unsigned Depth) {
  LoopBounds B;
  B.Lower.resize(Depth);
  B.Upper.resize(Depth);
  std::vector<AffineForm> Cur = simplify(std::move(Constraints));
  for (unsigned K = Depth; K-- > 0;) {
    std::vector<AffineForm> Lo, Up, Rest;
    for (AffineForm &F : Cur) {
      if (F.Vars[K] > 0)
        Lo.push_back(F);
      else if (F.Vars[K] < 0)
        Up.push_back(F);
      else
        Rest.push_back(F);
    }
    // c x + R >= 0: x >= ceil(-R / c) if c > 0, x <= floor(R / -c) if c < 0.
    for (const AffineForm &F : Lo) {
      Bound Bd{AffineForm(Depth), F.Vars[K]};
      Bd.Expr.add(F, -1);
      Bd.Expr.Vars[K] = 0;
      B.Lower[K].push_back(Bd);
    }
    for (const AffineForm &F : Up) {
      Bound Bd{F, -F.Vars[K]};
      Bd.Expr.Vars[K] = 0;
      B.Upper[K].push_back(Bd);
    }
    // Eliminate x: every lower bound at most every upper bound.
    for (const AffineForm &L : Lo)
      for (const AffineForm &U : Up) {
        AffineForm New(Depth);
        New.add(L, -U.Vars[K]).add(U, L.Vars[K]);
        assert(New.Vars[K] == 0 && "x was not eliminated");
        Rest.push_back(New);
      }
    Cur = simplify(std::move(Rest));
  }
  B.Conditions = std::move(Cur);
  return B;
}

//===----------------------------------------------------------------------===//
// Reading the nests (section 2)
//===----------------------------------------------------------------------===//

namespace {

class NestBuilder {
public:
  NestBuilder(const InductionVariables &IV, ArrayRef<const NaturalLoop *> Chain)
      : IV(IV), Chain(Chain) {}

  /// Fills \p N, or returns why it is not an affine nest.
  std::string build(LoopNest &N);

private:
  std::optional<AffineForm> affineOf(Value *V) const;

  const InductionVariables &IV;
  ArrayRef<const NaturalLoop *> Chain;
  SmallVector<PHINode *, 4> IVs; // Of the loops read so far.
};

/// \p V as an affine form of the IVs read so far and the symbols.
std::optional<AffineForm> NestBuilder::affineOf(Value *V) const {
  unsigned Depth = Chain.size();
  AffineForm R(Depth);
  if (auto *C = dyn_cast<ConstantInt>(V)) {
    if (C->getBitWidth() > 64)
      return std::nullopt;
    R.Const = C->getSExtValue();
    return R;
  }
  auto *I = dyn_cast<Instruction>(V);
  if (!I || !Chain.front()->contains(I->getParent())) {
    R.Symbols[V] = 1; // Defined before the nest.
    return R;
  }
  auto It = llvm::find(IVs, V);
  if (It != IVs.end()) {
    R.Vars[It - IVs.begin()] = 1;
    return R;
  }
  if (isa<SExtInst>(I) || isa<ZExtInst>(I))
    return affineOf(I->getOperand(0));
  auto *BO = dyn_cast<BinaryOperator>(I);
  if (!BO)
    return std::nullopt;
  std::optional<AffineForm> A = affineOf(BO->getOperand(0));
  std::optional<AffineForm> B = affineOf(BO->getOperand(1));
  if (!A || !B)
    return std::nullopt;
  auto IsConst = [](const AffineForm &F) {
    return !F.hasVars() && F.Symbols.empty();
  };
  switch (BO->getOpcode()) {
  case Instruction::Add:
    return A->add(*B);
  case Instruction::Sub:
    return A->add(*B, -1);
  case Instruction::Mul:
    if (IsConst(*B))
      return R.add(*A, B->Const);
    if (IsConst(*A))
      return R.add(*B, A->Const);
    return std::nullopt;
  case Instruction::Shl:
    if (IsConst(*B) && B->Const >= 0 && B->Const < 62)
      return R.add(*A, int64_t(1) << B->Const);
    return std::nullopt;
  default:
    return std::nullopt;
  }
}

std::string NestBuilder::build(LoopNest &N) {
  unsigned Depth = Chain.size();
  for (const NaturalLoop *L : Chain) {
    std::string Where = "%" + L->Header->getName().str() + ": ";
    const InductionVariables::TripCount *TC = IV.getTripCount(*L);
    if (!L->Preheader || !TC || TC->Cmp->getParent() != L->Header)
      return Where + "no trip count with the exit test in the header";
    ICmpInst *Cmp = TC->Cmp;
    CmpInst::Predicate Leave =
        TC->ExitOnTrue ? Cmp->getPredicate() : Cmp->getInversePredicate();
    auto *Phi = dyn_cast<PHINode>(Cmp->getOperand(0));
    Value *BoundV = Cmp->getOperand(1);
    if (!Phi || Phi->getParent() != L->Header) {
      Phi = dyn_cast<PHINode>(Cmp->getOperand(1));
      BoundV = Cmp->getOperand(0);
      Leave = CmpInst::getSwappedPredicate(Leave);
    }
    const Recurrence *Rec = Phi ? IV.getRecurrence(Phi) : nullptr;
    if (!Rec || !Rec->IsBasic || Phi->getParent() != L->Header ||
        !Rec->Step.isConstant() || Rec->Step.Const != 1)
      return Where + "the exit test is not on an IV counting up by 1";
    if (Leave != CmpInst::ICMP_EQ && Leave != CmpInst::ICMP_SGE &&
        Leave != CmpInst::ICMP_UGE)
      return Where + "the exit test is not == or >=";

    // Section 2: x >= Start and x <= Bound - 1.
    std::optional<AffineForm> Start =
        affineOf(Phi->getIncomingValueForBlock(L->Preheader));
    std::optional<AffineForm> Bd = affineOf(BoundV);
    if (!Start || !Bd)
      return Where + "a start or bound that is not affine";
    unsigned K = IVs.size();
    AffineForm Low(Depth), High(Depth);
    Low.Vars[K] = 1;
    Low.add(*Start, -1); // x - Start >= 0
    High.add(*Bd);
    High.Vars[K] -= 1;
    High.Const -= 1; // Bound - 1 - x >= 0
    N.Constraints.push_back(Low);
    N.Constraints.push_back(High);
    IVs.push_back(Phi);
    N.Loops.push_back(L);
    N.IVs.push_back(Phi);
    N.Names.push_back(Phi->getName().str());
  }
  return "";
}

bool sameVector(ArrayRef<DirectionEntry> A, ArrayRef<DirectionEntry> B) {
  if (A.size() != B.size())
    return false;
  for (unsigned K = 0; K < A.size(); ++K)
    if (A[K].Dir != B[K].Dir || A[K].Distance != B[K].Distance)
      return false;
  return true;
}

} // namespace

IterationSpaces::IterationSpaces(Function &F, const NaturalLoops &NL,
                                 const InductionVariables &IV,
                                 const Dependences &Deps) {
  ArrayRef<NaturalLoop> Loops = NL.loops();
  SmallVector<unsigned, 8> Children(Loops.size(), 0);
  for (const NaturalLoop &L : Loops)
    if (L.Parent >= 0)
      ++Children[L.Parent];

  for (const NaturalLoop &L : Loops) {
    if (Children[&L - Loops.begin()] != 0)
      continue;
    SmallVector<const NaturalLoop *, 4> Chain;
    for (const NaturalLoop *P = &L; P;
         P = P->Parent < 0 ? nullptr : &Loops[P->Parent])
      Chain.insert(Chain.begin(), P);

    LoopNest N;
    std::string Why = NestBuilder(IV, Chain).build(N);
    if (!Why.empty()) {
      Rejected.push_back({&L, Why});
      continue;
    }
    for (const Dependence &D : Deps.dependences()) {
      if (ArrayRef<const NaturalLoop *>(D.Loops) != ArrayRef(N.Loops))
        continue;
      if (llvm::none_of(N.DependenceVectors,
                        [&](auto &V) { return sameVector(V, D.Vector); }))
        N.DependenceVectors.push_back(D.Vector);
    }
    Nests.push_back(std::move(N));
  }
}

const LoopNest *IterationSpaces::nestOf(const NaturalLoop &Innermost) const {
  for (const LoopNest &N : Nests)
    if (N.Loops.back() == &Innermost)
      return &N;
  return nullptr;
}

//===----------------------------------------------------------------------===//
// Printing
//===----------------------------------------------------------------------===//

namespace {

void printBounds(raw_ostream &OS, ArrayRef<Bound> Bs, bool Lower,
                 ArrayRef<std::string> Names) {
  if (Bs.size() > 1)
    OS << (Lower ? "max(" : "min(");
  for (unsigned K = 0; K < Bs.size(); ++K) {
    if (K)
      OS << ", ";
    if (Bs[K].Divisor != 1) {
      OS << (Lower ? "ceil((" : "floor((");
      Bs[K].Expr.print(OS, Names);
      OS << ") / " << Bs[K].Divisor << ')';
    } else {
      Bs[K].Expr.print(OS, Names);
    }
  }
  if (Bs.size() > 1)
    OS << ')';
}

} // namespace

void IterationSpaces::print(raw_ostream &OS) const {
  if (Nests.empty() && Rejected.empty())
    OS << "  no loops\n";
  for (const LoopNest &N : Nests) {
    OS << "  nest";
    for (const NaturalLoop *L : N.Loops)
      OS << " %" << L->Header->getName();
    OS << ":\n    constraints:\n";
    for (const AffineForm &C : N.Constraints) {
      OS << "      ";
      printConstraint(OS, C, N.Names);
      OS << '\n';
    }
    LoopBounds B = fourierMotzkin(N.Constraints, N.Loops.size());
    OS << "    bounds (Fourier-Motzkin):\n";
    for (unsigned K = 0; K < N.Loops.size(); ++K) {
      OS << "      %" << N.Names[K] << " from ";
      printBounds(OS, B.Lower[K], /*Lower=*/true, N.Names);
      OS << " to ";
      printBounds(OS, B.Upper[K], /*Lower=*/false, N.Names);
      OS << '\n';
    }
    for (const AffineForm &C : B.Conditions) {
      OS << "    runs only if ";
      printConstraint(OS, C, N.Names);
      OS << '\n';
    }
    OS << "    dependence vectors:";
    if (N.DependenceVectors.empty())
      OS << " none";
    for (auto &V : N.DependenceVectors) {
      OS << " (";
      for (unsigned K = 0; K < V.size(); ++K) {
        if (K)
          OS << ", ";
        if (V[K].Distance)
          OS << *V[K].Distance;
        else
          OS << V[K].Dir;
      }
      OS << ')';
    }
    OS << '\n';
  }
  for (auto &[L, Why] : Rejected)
    OS << "  loop %" << L->Header->getName() << ": not an affine nest: " << Why
       << '\n';
}

AnalysisKey IterationSpaceAnalysis::Key;

IterationSpaces IterationSpaceAnalysis::run(Function &F,
                                            FunctionAnalysisManager &FAM) {
  return IterationSpaces(F, FAM.getResult<NaturalLoopsAnalysis>(F),
                         FAM.getResult<InductionVariablesAnalysis>(F),
                         FAM.getResult<DependencesAnalysis>(F));
}

PreservedAnalyses IterationSpacePrinterPass::run(Function &F,
                                                 FunctionAnalysisManager &FAM) {
  if (F.isDeclaration())
    return PreservedAnalyses::all();
  OS << "Iteration spaces for function '" << F.getName() << "':\n";
  FAM.getResult<IterationSpaceAnalysis>(F).print(OS);
  return PreservedAnalyses::all();
}

} // namespace compalgo
