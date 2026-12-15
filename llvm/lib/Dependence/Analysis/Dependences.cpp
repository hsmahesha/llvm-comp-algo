//===- Dependences.cpp - Data dependences between memory accesses ---------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Dependence testing of array subscripts. The explanation is in
// include/CompAlgo/Dependence/Analysis/Dependences.h; the section numbers
// below refer to it.
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes='print<dependence>' \
//         -disable-output test.ll
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Dependence/Analysis/Dependences.h"
#include "CompAlgo/Essentials/Analysis/NaturalLoops.h"
#include "CompAlgo/Interprocedural/Analysis/PointsTo.h"
#include "CompAlgo/Loops/Analysis/InductionVariables.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/PostOrderIterator.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/GlobalVariable.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Operator.h"
#include "llvm/Support/Debug.h"
#include "llvm/Support/raw_ostream.h"
#include <cstdlib>
#include <numeric>

#ifndef NDEBUG
#include "llvm/Analysis/DependenceAnalysis.h"
#include "llvm/Analysis/ScalarEvolutionExpressions.h"
#endif

using namespace llvm;

#define DEBUG_TYPE "dependence"

namespace compalgo {

unsigned Dependence::carriedLevel() const {
  for (unsigned L = 0; L < Vector.size(); ++L)
    if (Vector[L].Dir != '=')
      return L + 1;
  return 0;
}

//===----------------------------------------------------------------------===//
// Affine subscripts (section 3)
//===----------------------------------------------------------------------===//

namespace {

/// Const + sum Coeff * k_Loop + sum Coeff * Symbol, where k_Loop is the
/// iteration number of Loop and a Symbol is a value from outside the loops.
struct Affine {
  int64_t Const = 0;
  MapVector<const NaturalLoop *, int64_t> Loops;
  MapVector<Value *, int64_t> Symbols;

  /// *this += Scale * O.
  void add(const Affine &O, int64_t Scale) {
    Const += Scale * O.Const;
    for (auto &[L, C] : O.Loops)
      Loops[L] += Scale * C;
    for (auto &[V, C] : O.Symbols)
      Symbols[V] += Scale * C;
  }
  int64_t coeff(const NaturalLoop *L) const { return Loops.lookup(L); }
};

/// A load or store, its loops and its subscripts.
struct Access {
  Instruction *I = nullptr;
  bool IsWrite = false;
  Type *AccessTy = nullptr;
  Value *Base = nullptr;
  /// The getelementptr's source element type, or null without one.
  Type *ArrayTy = nullptr;
  SmallVector<Value *, 4> Subscripts;
  /// The loops around the access, outermost first.
  SmallVector<const NaturalLoop *, 4> Nest;
};

/// Is \p V an object that nothing else can point into (section 6)?
bool isIdentifiedObject(const Value *V) {
  if (isa<AllocaInst>(V) || isa<GlobalVariable>(V))
    return true;
  if (auto *A = dyn_cast<Argument>(V))
    return A->hasNoAliasAttr();
  return false;
}

} // namespace

//===----------------------------------------------------------------------===//
// The builder
//===----------------------------------------------------------------------===//

class DependenceBuilder {
public:
  DependenceBuilder(Dependences &Result, Function &F, const NaturalLoops &NL,
                    const InductionVariables &IV,
                    const NaturalLoop *First = nullptr,
                    const NaturalLoop *Second = nullptr,
                    const PointsTo *PT = nullptr)
      : Result(Result), F(F), NL(NL), IV(IV), PT(PT), First(First),
        Second(Second) {}
  void run();

private:
  /// The outcome of testing one pair, X before Y (sections 4 and 5).
  struct PairResult {
    const char *IndependentBy = nullptr;
    SmallVector<DirectionEntry, 4> Vector;
    bool Confused = false;
  };

  std::optional<Access> describe(Instruction &I);
  std::optional<Affine> toAffine(Value *V, const Access &A, unsigned Depth);
  std::optional<int64_t> maxIteration(const NaturalLoop *L) const;
  PairResult testPair(const Access &X, const Access &Y,
                      ArrayRef<const NaturalLoop *> Common);
  void addDependences(const Access &X, const Access &Y,
                      ArrayRef<const NaturalLoop *> Common,
                      const PairResult &R);

  Dependences &Result;
  Function &F;
  const NaturalLoops &NL;
  const InductionVariables &IV;
  const PointsTo *PT;

  /// Section 9: the loop whose iteration numbers are taken as another's.
  const NaturalLoop *First, *Second;
  const NaturalLoop *canon(const NaturalLoop *L) const {
    return L == Second ? First : L;
  }
};

std::optional<Access> DependenceBuilder::describe(Instruction &I) {
  Access A;
  A.I = &I;
  Value *Ptr;
  if (auto *LI = dyn_cast<LoadInst>(&I)) {
    if (!LI->isSimple())
      return std::nullopt;
    Ptr = LI->getPointerOperand();
    A.AccessTy = LI->getType();
  } else if (auto *SI = dyn_cast<StoreInst>(&I)) {
    if (!SI->isSimple())
      return std::nullopt;
    Ptr = SI->getPointerOperand();
    A.AccessTy = SI->getValueOperand()->getType();
    A.IsWrite = true;
  } else {
    return std::nullopt;
  }

  for (const NaturalLoop *L = NL.getLoopFor(I.getParent()); L;
       L = L->Parent < 0 ? nullptr : &NL.loops()[L->Parent])
    A.Nest.insert(A.Nest.begin(), L);
  if (A.Nest.empty())
    return std::nullopt; // Not in a loop.

  // Section 3: the base and the subscripts of a getelementptr.
  if (auto *GEP = dyn_cast<GetElementPtrInst>(Ptr)) {
    A.Base = GEP->getPointerOperand();
    A.ArrayTy = GEP->getSourceElementType();
    A.Subscripts.append(GEP->idx_begin(), GEP->idx_end());
  } else {
    A.Base = Ptr;
  }
  return A;
}

/// Section 3: \p V as an affine function of the iteration numbers of the
/// loops around \p A, or nullopt.
std::optional<Affine> DependenceBuilder::toAffine(Value *V, const Access &A,
                                                  unsigned Depth) {
  if (Depth > 16)
    return std::nullopt;
  Affine R;
  if (auto *C = dyn_cast<ConstantInt>(V)) {
    if (C->getBitWidth() > 64)
      return std::nullopt;
    R.Const = C->getSExtValue();
    return R;
  }

  // A value from outside the loops around the access is a symbol.
  auto *I = dyn_cast<Instruction>(V);
  if (!I || llvm::none_of(A.Nest, [&](const NaturalLoop *L) {
        return L->contains(I->getParent());
      })) {
    R.Symbols[V] = 1;
    return R;
  }

  // A basic IV {Start, +, Step} is Start + Step * k.
  if (isa<PHINode>(I)) {
    const Recurrence *Rec = IV.getRecurrence(I);
    if (!Rec || !Rec->IsBasic || !Rec->Step.isConstant())
      return std::nullopt;
    R.Const = Rec->Start.Const;
    for (auto &[T, C] : Rec->Start.Terms) {
      std::optional<Affine> Term = toAffine(T, A, Depth + 1);
      if (!Term)
        return std::nullopt;
      R.add(*Term, C);
    }
    R.Loops[canon(Rec->Loop)] += Rec->Step.Const;
    return R;
  }

  // Sign and zero extensions are taken as exact (section 8: no wrapping).
  if (isa<SExtInst>(I) || isa<ZExtInst>(I))
    return toAffine(I->getOperand(0), A, Depth + 1);

  auto *BO = dyn_cast<BinaryOperator>(I);
  if (!BO)
    return std::nullopt;
  std::optional<Affine> L = toAffine(BO->getOperand(0), A, Depth + 1);
  std::optional<Affine> Rt = toAffine(BO->getOperand(1), A, Depth + 1);
  if (!L || !Rt)
    return std::nullopt;
  auto IsConst = [](const Affine &E) {
    return E.Loops.empty() && E.Symbols.empty();
  };
  switch (BO->getOpcode()) {
  case Instruction::Or:
    // `or disjoint` has no common bits set: it is an add (InstCombine
    // writes 2*i + 1 that way).
    if (!cast<PossiblyDisjointInst>(BO)->isDisjoint())
      return std::nullopt;
    [[fallthrough]];
  case Instruction::Add:
    R = *L;
    R.add(*Rt, 1);
    return R;
  case Instruction::Sub:
    R = *L;
    R.add(*Rt, -1);
    return R;
  case Instruction::Mul:
    if (IsConst(*Rt)) {
      R.add(*L, Rt->Const);
      return R;
    }
    if (IsConst(*L)) {
      R.add(*Rt, L->Const);
      return R;
    }
    return std::nullopt;
  case Instruction::Shl:
    if (IsConst(*Rt) && Rt->Const >= 0 && Rt->Const < 62) {
      R.add(*L, int64_t(1) << Rt->Const);
      return R;
    }
    return std::nullopt;
  default:
    return std::nullopt;
  }
}

/// The largest iteration number of \p L, if known: its backedge-taken
/// count (the mini-SCEV's trip count, section 4 of InductionVariables.h).
std::optional<int64_t>
DependenceBuilder::maxIteration(const NaturalLoop *L) const {
  const InductionVariables::TripCount *TC = IV.getTripCount(*L);
  if (!TC || !TC->Condition.empty() || !TC->Count.isConstant())
    return std::nullopt;
  return TC->Count.Const;
}

/// Sections 4 and 6: test X against Y, X first in program order.
DependenceBuilder::PairResult
DependenceBuilder::testPair(const Access &X, const Access &Y,
                            ArrayRef<const NaturalLoop *> Common) {
  PairResult R;
  R.Vector.resize(Common.size());

  // Section 6: aliasing.
  if (X.Base != Y.Base) {
    if (isIdentifiedObject(X.Base) && isIdentifiedObject(Y.Base)) {
      R.IndependentBy = "different objects";
      return R;
    }
    if (PT && !PT->mayAlias(X.Base, Y.Base)) {
      R.IndependentBy = "disjoint points-to sets";
      return R;
    }
    R.Confused = true;
    return R;
  }
  if (X.ArrayTy != Y.ArrayTy || X.AccessTy != Y.AccessTy ||
      X.Subscripts.size() != Y.Subscripts.size()) {
    R.Confused = true;
    return R;
  }

  // The distance found so far at each level, if any.
  SmallVector<std::optional<int64_t>, 4> Distance(Common.size());
  auto LevelOf = [&](const NaturalLoop *L) -> int {
    auto It = llvm::find(Common, L);
    return It == Common.end() ? -1 : int(It - Common.begin());
  };

  for (unsigned S = 0; S < X.Subscripts.size(); ++S) {
    std::optional<Affine> Fx = toAffine(X.Subscripts[S], X, 0);
    std::optional<Affine> Gy = toAffine(Y.Subscripts[S], Y, 0);
    if (!Fx || !Gy)
      continue; // Not affine: no information from this subscript.

    // The dependence equation  sum a k - sum b k' = Cst  (section 3),
    // a the coefficients of X, b those of Y. Symbols must cancel out.
    Affine Diff = *Gy;
    Diff.add(*Fx, -1);
    if (llvm::any_of(Diff.Symbols, [](auto &P) { return P.second != 0; }))
      continue; // e.g. A[i] vs A[i + n]: needs symbolic tests.
    int64_t Cst = Diff.Const;

    SmallVector<const NaturalLoop *, 4> Used;
    for (const Affine *E : {&*Fx, &*Gy})
      for (auto &[L, C] : E->Loops)
        if (C != 0 && !llvm::is_contained(Used, L))
          Used.push_back(L);

    // ZIV: both sides constant.
    if (Used.empty()) {
      if (Cst != 0) {
        R.IndependentBy = "ZIV test";
        return R;
      }
      continue;
    }

    // SIV: one loop, common to both accesses.
    int Level = Used.size() == 1 ? LevelOf(Used[0]) : -1;
    if (Level >= 0) {
      const NaturalLoop *L = Used[0];
      int64_t A = Fx->coeff(L), B = Gy->coeff(L);
      std::optional<int64_t> Max = maxIteration(L);
      if (A == B) {
        // Strong SIV: a k + c1 = a k' + c2, so d = k' - k = -Cst / a.
        if (Cst % A != 0) {
          R.IndependentBy = "strong SIV test";
          return R;
        }
        int64_t D = -Cst / A;
        if (Max && std::abs(D) > *Max) {
          R.IndependentBy = "strong SIV test (distance beyond trip count)";
          return R;
        }
        if (Distance[Level] && *Distance[Level] != D) {
          R.IndependentBy = "conflicting distances";
          return R;
        }
        Distance[Level] = D;
        continue;
      }
      if (A == 0 || B == 0) {
        // Weak-zero SIV: the one iteration that touches the fixed element.
        int64_t Coeff = A == 0 ? -B : A; // Coeff * k = Cst.
        if (Cst % Coeff != 0 || Cst / Coeff < 0 ||
            (Max && Cst / Coeff > *Max)) {
          R.IndependentBy = "weak-zero SIV test";
          return R;
        }
        continue;
      }
    }

    // GCD test for the rest.
    int64_t G = 0;
    for (const Affine *E : {&*Fx, &*Gy})
      for (auto &[L, C] : E->Loops)
        G = std::gcd(G, std::abs(C));
    if (G != 0 && Cst % G != 0) {
      R.IndependentBy = "GCD test";
      return R;
    }
  }

  for (unsigned L = 0; L < Common.size(); ++L) {
    if (!Distance[L])
      continue;
    int64_t D = *Distance[L];
    R.Vector[L].Distance = D;
    R.Vector[L].Dir = D > 0 ? '<' : D == 0 ? '=' : '>';
  }
  return R;
}

/// Section 5: split a leading '*', orient each vector, and record the
/// dependences.
void DependenceBuilder::addDependences(const Access &X, const Access &Y,
                                       ArrayRef<const NaturalLoop *> Common,
                                       const PairResult &R) {
  // Split: every vector up to its first entry that is not '='.
  SmallVector<SmallVector<DirectionEntry, 4>, 4> Vectors;
  SmallVector<SmallVector<DirectionEntry, 4>, 4> Work = {R.Vector};
  while (!Work.empty()) {
    SmallVector<DirectionEntry, 4> V = Work.pop_back_val();
    auto It = llvm::find_if(V, [](auto &E) { return E.Dir != '='; });
    if (It == V.end() || It->Dir != '*') {
      Vectors.push_back(V);
      continue;
    }
    for (char D : {'<', '=', '>'}) {
      SmallVector<DirectionEntry, 4> W = V;
      W[It - V.begin()].Dir = D;
      if (D == '=')
        W[It - V.begin()].Distance = 0;
      Work.push_back(W);
    }
  }

  bool Self = X.I == Y.I;
  // Rank 0: '<' first (X is the source), 1: all '=', 2: '>' first.
  auto Rank = [](const SmallVector<DirectionEntry, 4> &V) {
    auto It = llvm::find_if(V, [](auto &E) { return E.Dir != '='; });
    return It == V.end() ? 1 : It->Dir == '<' ? 0 : 2;
  };
  auto LeadLevel = [](const SmallVector<DirectionEntry, 4> &V) {
    return llvm::find_if(V, [](auto &E) { return E.Dir != '='; }) - V.begin();
  };
  // A stable order for printing: by rank, then outer levels first.
  llvm::stable_sort(Vectors, [&](auto &A, auto &B) {
    return std::make_pair(Rank(A), LeadLevel(A)) <
           std::make_pair(Rank(B), LeadLevel(B));
  });

  for (auto &V : Vectors) {
    int Lead = Rank(V);
    if (Self && Lead != 0)
      continue; // The same dependences again, or the same instance.
    Dependence D;
    D.Loops.assign(Common.begin(), Common.end());
    D.Confused = R.Confused;
    D.Vector = V;
    const Access *Src = &X, *Sink = &Y;
    if (Lead == 2) {
      std::swap(Src, Sink);
      for (DirectionEntry &E : D.Vector) {
        E.Dir = E.Dir == '<' ? '>' : E.Dir == '>' ? '<' : E.Dir;
        if (E.Distance)
          E.Distance = -*E.Distance;
      }
    }
    D.Src = Src->I;
    D.Sink = Sink->I;
    D.Kind = Src->IsWrite && Sink->IsWrite ? Dependence::Output
             : Src->IsWrite                ? Dependence::Flow
                                           : Dependence::Anti;
    Result.Deps.push_back(D);
  }
}

void DependenceBuilder::run() {
  // The accesses in program order: blocks in reverse postorder.
  SmallVector<Access, 16> Accesses;
  for (BasicBlock *BB : ReversePostOrderTraversal<Function *>(&F))
    for (Instruction &I : *BB)
      if (std::optional<Access> A = describe(I))
        Accesses.push_back(*A);

  for (unsigned I = 0; I < Accesses.size(); ++I) {
    for (unsigned J = I; J < Accesses.size(); ++J) {
      const Access &X = Accesses[I], &Y = Accesses[J];
      if (!X.IsWrite && !Y.IsWrite)
        continue; // Input dependences do not matter (section 1).
      SmallVector<const NaturalLoop *, 4> Common;
      for (unsigned L = 0; L < std::min(X.Nest.size(), Y.Nest.size()); ++L) {
        if (canon(X.Nest[L]) != canon(Y.Nest[L]))
          break;
        Common.push_back(canon(X.Nest[L]));
      }
      if (Common.empty())
        continue;
      PairResult R = testPair(X, Y, Common);
      if (R.IndependentBy) {
        Result.Indeps.push_back({X.I, Y.I, R.IndependentBy});
        continue;
      }
      addDependences(X, Y, Common, R);
    }
  }
}

Dependences::Dependences(Function &F, const NaturalLoops &NL,
                         const InductionVariables &IV, const PointsTo *PT) {
  DependenceBuilder(*this, F, NL, IV, nullptr, nullptr, PT).run();
}

Dependences::Dependences(Function &F, const NaturalLoops &NL,
                         const InductionVariables &IV, const NaturalLoop &First,
                         const NaturalLoop &Second) {
  DependenceBuilder(*this, F, NL, IV, &First, &Second).run();
}

//===----------------------------------------------------------------------===//
// Printing
//===----------------------------------------------------------------------===//

namespace {

/// "store %p" or "load %p", by the pointer operand.
void printAccess(raw_ostream &OS, const Instruction *I) {
  OS << (isa<StoreInst>(I) ? "store " : "load ");
  getLoadStorePointerOperand(I)->printAsOperand(OS, /*PrintType=*/false);
}

} // namespace

void Dependences::print(raw_ostream &OS) const {
  if (Deps.empty() && Indeps.empty())
    OS << "  no memory accesses in loops\n";
  static const char *KindNames[] = {"flow", "anti", "output"};
  for (const Dependence &D : Deps) {
    OS << "  " << KindNames[D.Kind] << ": ";
    printAccess(OS, D.Src);
    OS << " -> ";
    printAccess(OS, D.Sink);
    OS << "  (";
    for (unsigned L = 0; L < D.Vector.size(); ++L) {
      if (L)
        OS << ", ";
      if (D.Vector[L].Distance)
        OS << *D.Vector[L].Distance;
      else
        OS << D.Vector[L].Dir;
    }
    OS << ")  ";
    if (unsigned Level = D.carriedLevel())
      OS << "carried by %" << D.Loops[Level - 1]->Header->getName();
    else
      OS << "loop independent";
    if (D.Confused)
      OS << "  confused";
    OS << '\n';
  }
  for (const Independence &I : Indeps) {
    OS << "  independent: ";
    printAccess(OS, I.X);
    OS << ", ";
    printAccess(OS, I.Y);
    OS << "  (" << I.Reason << ")\n";
  }
}

//===----------------------------------------------------------------------===//
// Self-check against DependenceAnalysis (section 7)
//===----------------------------------------------------------------------===//

#ifndef NDEBUG
namespace {

void checkAgainstDA(Function &F, FunctionAnalysisManager &FAM,
                    const Dependences &Deps) {
  auto &DI = FAM.getResult<DependenceAnalysis>(F);
  for (const Dependence &D : Deps.dependences()) {
    if (D.Confused)
      continue;
    std::unique_ptr<llvm::Dependence> Theirs = DI.depends(D.Src, D.Sink);
    if (!Theirs || Theirs->isConfused() ||
        Theirs->getLevels() != D.Vector.size())
      continue;
    for (unsigned L = 0; L < D.Vector.size(); ++L) {
      auto *C = dyn_cast_or_null<SCEVConstant>(Theirs->getDistance(L + 1));
      if (!D.Vector[L].Distance || !C)
        continue;
      LLVM_DEBUG(dbgs() << "dependence: checked distance "
                        << *D.Vector[L].Distance << " at level " << L + 1
                        << " against DependenceAnalysis\n");
      if (C->getAPInt().getSExtValue() != *D.Vector[L].Distance) {
        errs() << "dependence: " << *D.Src << "  ->" << *D.Sink << "\n  level "
               << L + 1 << ": mine " << *D.Vector[L].Distance
               << ", DependenceAnalysis " << *C << '\n';
        llvm_unreachable("a distance disagrees with DependenceAnalysis");
      }
    }
  }
}

} // namespace
#endif

AnalysisKey DependencesAnalysis::Key;

Dependences DependencesAnalysis::run(Function &F,
                                     FunctionAnalysisManager &FAM) {
  auto &NL = FAM.getResult<NaturalLoopsAnalysis>(F);
  auto &IV = FAM.getResult<InductionVariablesAnalysis>(F);
  // Section 6: a module analysis is only read if already computed; if it
  // is ever invalidated, so is this result.
  auto &MAMProxy = FAM.getResult<ModuleAnalysisManagerFunctionProxy>(F);
  const PointsTo *PT =
      MAMProxy.getCachedResult<PointsToAnalysis>(*F.getParent());
  if (PT)
    MAMProxy.registerOuterAnalysisInvalidation<PointsToAnalysis,
                                               DependencesAnalysis>();
  Dependences D(F, NL, IV, PT);
#ifndef NDEBUG
  checkAgainstDA(F, FAM, D);
#endif
  return D;
}

PreservedAnalyses DependencesPrinterPass::run(Function &F,
                                              FunctionAnalysisManager &FAM) {
  if (F.isDeclaration())
    return PreservedAnalyses::all();
  OS << "Dependences for function '" << F.getName() << "':\n";
  FAM.getResult<DependencesAnalysis>(F).print(OS);
  return PreservedAnalyses::all();
}

} // namespace compalgo
