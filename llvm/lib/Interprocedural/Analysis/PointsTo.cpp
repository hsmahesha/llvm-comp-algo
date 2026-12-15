//===- PointsTo.cpp - Andersen and Steensgaard points-to analysis ---------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The explanation is in include/CompAlgo/Interprocedural/Analysis/PointsTo.h;
// the section numbers below refer to it.
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Interprocedural/Analysis/PointsTo.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/IntrinsicInst.h"
#include "llvm/IR/Module.h"
#include "llvm/Support/raw_ostream.h"
#include <optional>

using namespace llvm;

namespace compalgo {

unsigned PointsTo::nodeOf(const Value *V) {
  if (V) {
    auto [It, New] = NodeIds.try_emplace(V, Values.size());
    if (!New)
      return It->second;
  }
  Values.push_back(V);
  return Values.size() - 1;
}

unsigned PointsTo::objectOf(const Value *V) {
  if (V) {
    auto [It, New] = ObjectIds.try_emplace(V, Objects.size());
    if (!New)
      return It->second;
  }
  Objects.push_back(V);
  return Objects.size() - 1;
}

//===----------------------------------------------------------------------===//
// Constraints (sections 3 and 4)
//===----------------------------------------------------------------------===//

class ConstraintBuilder {
public:
  explicit ConstraintBuilder(PointsTo &PT) : PT(PT) {}
  void build(Module &M);

private:
  using Kind = PointsToConstraint::KindTy;
  void add(Kind K, unsigned Dst, std::optional<unsigned> Src) {
    if (Src)
      PT.Constraints.push_back({K, Dst, *Src});
  }
  void copy(Value *Dst, Value *Src) {
    add(Kind::Copy, PT.nodeOf(Dst), ptr(Src));
  }
  /// p = *ext.
  void fromOutside(Value *V) {
    PT.Constraints.push_back({Kind::Load, PT.nodeOf(V), PT.ExtPtr});
  }
  /// *ext = p.
  void escape(Value *V) { add(Kind::Store, PT.ExtPtr, ptr(V)); }
  std::optional<unsigned> ptr(Value *V);
  unsigned retNode(Function *F);
  void initializer(unsigned GlobalNode, Constant *C);
  void instruction(Instruction &I);
  void call(CallBase &CB);
  /// Section 4: whatever is not handled.
  void unknown(Instruction &I);

  PointsTo &PT;
  DenseMap<Function *, unsigned> RetNodes;
};

/// The node of a pointer operand; nothing for null and undef, which point
/// nowhere.
std::optional<unsigned> ConstraintBuilder::ptr(Value *V) {
  if (isa<ConstantPointerNull>(V) || isa<UndefValue>(V))
    return std::nullopt;
  if (auto *CE = dyn_cast<ConstantExpr>(V)) {
    // A GEP or cast of a global points where the global does.
    if (CE->getOpcode() == Instruction::GetElementPtr || CE->isCast()) {
      if (CE->getOpcode() != Instruction::IntToPtr)
        return ptr(CE->getOperand(0));
    }
    bool New = !PT.NodeIds.count(CE);
    unsigned N = PT.nodeOf(CE);
    if (New)
      fromOutside(CE);
    return N;
  }
  return PT.nodeOf(V);
}

/// One node for everything \p F returns.
unsigned ConstraintBuilder::retNode(Function *F) {
  auto [It, New] = RetNodes.try_emplace(F, 0);
  if (New)
    It->second = PT.nodeOf(nullptr);
  return It->second;
}

/// The pointers in \p C go into the global's contents: *g >= pts(c).
void ConstraintBuilder::initializer(unsigned GlobalNode, Constant *C) {
  if (C->getType()->isPointerTy()) {
    add(Kind::Store, GlobalNode, ptr(C));
    return;
  }
  if (isa<ConstantAggregate>(C))
    for (Value *Op : C->operands())
      initializer(GlobalNode, cast<Constant>(Op));
}

void ConstraintBuilder::build(Module &M) {
  // The outside world: ext = &external, *external >= {external}.
  PT.Ext = PT.objectOf(nullptr);
  PT.ExtPtr = PT.nodeOf(nullptr);
  add(Kind::AddrOf, PT.ExtPtr, PT.Ext);
  add(Kind::Store, PT.ExtPtr, PT.ExtPtr);

  for (GlobalVariable &G : M.globals()) {
    unsigned N = PT.nodeOf(&G);
    add(Kind::AddrOf, N, PT.objectOf(&G));
    if (!G.hasLocalLinkage())
      escape(&G);
    if (G.hasInitializer())
      initializer(N, G.getInitializer());
  }
  for (Function &F : M) {
    add(Kind::AddrOf, PT.nodeOf(&F), PT.objectOf(&F));
    if (F.isDeclaration())
      continue;
    // Callers we cannot see pass anything.
    bool Exposed = !F.hasLocalLinkage() || F.hasAddressTaken();
    for (Argument &A : F.args())
      if (A.getType()->isPointerTy() && Exposed)
        fromOutside(&A);
    for (BasicBlock &BB : F)
      for (Instruction &I : BB)
        instruction(I);
  }
}

void ConstraintBuilder::instruction(Instruction &I) {
  Type *Ty = I.getType();
  if (isa<AllocaInst>(I)) {
    add(Kind::AddrOf, PT.nodeOf(&I), PT.objectOf(&I));
  } else if (auto *L = dyn_cast<LoadInst>(&I)) {
    if (Ty->isPointerTy())
      add(Kind::Load, PT.nodeOf(L), ptr(L->getPointerOperand()));
    else if (Ty->isPtrOrPtrVectorTy())
      unknown(I);
  } else if (auto *S = dyn_cast<StoreInst>(&I)) {
    Type *VT = S->getValueOperand()->getType();
    if (VT->isPointerTy()) {
      if (std::optional<unsigned> P = ptr(S->getPointerOperand()))
        add(Kind::Store, *P, ptr(S->getValueOperand()));
    } else if (VT->isPtrOrPtrVectorTy()) {
      unknown(I);
    }
  } else if (isa<GetElementPtrInst>(I) || isa<BitCastInst>(I) ||
             isa<AddrSpaceCastInst>(I) || isa<FreezeInst>(I)) {
    if (Ty->isPointerTy())
      copy(&I, I.getOperand(0));
    else
      unknown(I);
  } else if (isa<PHINode>(I) || isa<SelectInst>(I)) {
    if (Ty->isPointerTy()) {
      for (Value *Op : I.operands())
        if (Op->getType()->isPointerTy())
          copy(&I, Op);
    } else if (Ty->isPtrOrPtrVectorTy()) {
      unknown(I);
    }
  } else if (isa<PtrToIntInst>(I)) {
    escape(I.getOperand(0));
  } else if (isa<IntToPtrInst>(I)) {
    fromOutside(&I);
  } else if (auto *R = dyn_cast<ReturnInst>(&I)) {
    Value *V = R->getReturnValue();
    if (V && V->getType()->isPointerTy()) {
      Function *F = I.getFunction();
      add(Kind::Copy, retNode(F), ptr(V));
      if (!F->hasLocalLinkage())
        escape(V);
    }
  } else if (auto *CB = dyn_cast<CallBase>(&I)) {
    call(*CB);
  } else if (isa<ICmpInst>(I) || !I.getType()->isPtrOrPtrVectorTy()) {
    // Comparisons and arithmetic on non-pointers move no pointers, unless
    // a pointer operand is used in a way not modelled above.
    if (!isa<ICmpInst>(I) && llvm::any_of(I.operands(), [](Value *Op) {
          return Op->getType()->isPtrOrPtrVectorTy();
        }))
      unknown(I);
  } else {
    unknown(I);
  }
}

void ConstraintBuilder::call(CallBase &CB) {
  if (auto *II = dyn_cast<IntrinsicInst>(&CB)) {
    // memcpy(d, s): *d >= *s, through a helper node t = *s; *d = t.
    if (auto *MT = dyn_cast<MemTransferInst>(II)) {
      unsigned T = PT.nodeOf(nullptr);
      add(Kind::Load, T, ptr(MT->getRawSource()));
      if (std::optional<unsigned> D = ptr(MT->getRawDest()))
        add(Kind::Store, *D, T);
      return;
    }
    // A few intrinsics return their pointer operand; the others (memset,
    // lifetime, assume, ...) do not move pointers.
    if (CB.getType()->isPointerTy())
      copy(&CB, CB.getArgOperand(0));
    return;
  }

  Function *Callee = CB.getCalledFunction();
  if (Callee && !Callee->isDeclaration()) {
    // Arguments to parameters, the return to the call: plain copies.
    for (unsigned K = 0; K < CB.arg_size(); ++K) {
      Value *Arg = CB.getArgOperand(K);
      if (!Arg->getType()->isPtrOrPtrVectorTy())
        continue;
      if (K < Callee->arg_size() && Arg->getType()->isPointerTy())
        copy(Callee->getArg(K), Arg);
      else
        escape(Arg); // Varargs.
    }
    if (CB.getType()->isPointerTy())
      PT.Constraints.push_back({Kind::Copy, PT.nodeOf(&CB), retNode(Callee)});
    return;
  }

  // Section 4: an external or indirect call.
  for (Value *Arg : CB.args())
    if (Arg->getType()->isPointerTy())
      escape(Arg);
  if (CB.getType()->isPointerTy()) {
    if (CB.hasRetAttr(Attribute::NoAlias))
      add(Kind::AddrOf, PT.nodeOf(&CB), PT.objectOf(&CB)); // malloc.
    else
      fromOutside(&CB);
  }
}

void ConstraintBuilder::unknown(Instruction &I) {
  for (Value *Op : I.operands())
    if (Op->getType()->isPointerTy())
      escape(Op);
  if (I.getType()->isPointerTy())
    fromOutside(&I);
}

//===----------------------------------------------------------------------===//
// Andersen (section 5)
//===----------------------------------------------------------------------===//

namespace {

/// A |= B; true if A grew. (B.test(A): B has a bit that A lacks.)
bool unionInto(BitVector &A, const BitVector &B) {
  if (!B.test(A))
    return false;
  A |= B;
  return true;
}

} // namespace

void PointsTo::solveAndersen() {
  unsigned NumObjects = Objects.size();
  std::vector<BitVector> Sets(Values.size(), BitVector(NumObjects));
  std::vector<BitVector> Contents(NumObjects, BitVector(NumObjects));
  bool Changed = true;
  while (Changed) {
    Changed = false;
    for (const PointsToConstraint &C : Constraints) {
      switch (C.Kind) {
      case PointsToConstraint::AddrOf:
        if (!Sets[C.Dst].test(C.Src)) {
          Sets[C.Dst].set(C.Src);
          Changed = true;
        }
        break;
      case PointsToConstraint::Copy:
        Changed |= unionInto(Sets[C.Dst], Sets[C.Src]);
        break;
      case PointsToConstraint::Load:
        for (unsigned O : Sets[C.Src].set_bits())
          Changed |= unionInto(Sets[C.Dst], Contents[O]);
        break;
      case PointsToConstraint::Store:
        for (unsigned O : Sets[C.Dst].set_bits())
          Changed |= unionInto(Contents[O], Sets[C.Src]);
        break;
      }
    }
    // Section 4: external code writes all it reaches into all it reaches.
    BitVector Reach = Contents[Ext];
    for (unsigned O : Reach.set_bits()) {
      Changed |= unionInto(Contents[O], Contents[Ext]);
      Changed |= unionInto(Contents[Ext], Contents[O]);
    }
  }
  AndersenSets = std::move(Sets);
  AndersenContents = std::move(Contents);
}

//===----------------------------------------------------------------------===//
// Steensgaard (section 6)
//===----------------------------------------------------------------------===//

namespace {

/// Union-find over locations, each class with at most one pointee class.
class Unifier {
public:
  explicit Unifier(unsigned N) {
    for (unsigned K = 0; K < N; ++K)
      fresh();
  }
  unsigned find(unsigned X) {
    while (Parent[X] != X)
      X = Parent[X] = Parent[Parent[X]]; // Path halving.
    return X;
  }
  /// The class \p X points to, made up if it has none yet.
  unsigned pointee(unsigned X) {
    X = find(X);
    if (Pointee[X] < 0) {
      unsigned New = fresh();
      Pointee[X] = New;
    }
    return find(Pointee[X]);
  }
  bool hasPointee(unsigned X) { return Pointee[find(X)] >= 0; }
  /// Merge two classes, then what they point to.
  void join(unsigned A, unsigned B) {
    A = find(A);
    B = find(B);
    if (A == B)
      return;
    Parent[B] = A;
    int PA = Pointee[A], PB = Pointee[B];
    if (PA < 0)
      Pointee[A] = PB;
    else if (PB >= 0)
      join(PA, PB);
  }

private:
  unsigned fresh() {
    Parent.push_back(Parent.size());
    Pointee.push_back(-1);
    return Parent.size() - 1;
  }
  std::vector<unsigned> Parent;
  std::vector<int> Pointee;
};

} // namespace

void PointsTo::solveSteensgaard() {
  // Locations: the nodes, then the objects.
  unsigned NumNodes = Values.size(), NumObjects = Objects.size();
  Unifier U(NumNodes + NumObjects);
  for (const PointsToConstraint &C : Constraints) {
    switch (C.Kind) {
    case PointsToConstraint::AddrOf:
      U.join(U.pointee(C.Dst), NumNodes + C.Src);
      break;
    case PointsToConstraint::Copy:
      U.join(U.pointee(C.Dst), U.pointee(C.Src));
      break;
    case PointsToConstraint::Load:
      U.join(U.pointee(C.Dst), U.pointee(U.pointee(C.Src)));
      break;
    case PointsToConstraint::Store:
      U.join(U.pointee(U.pointee(C.Dst)), U.pointee(C.Src));
      break;
    }
  }
  // pts(n): the objects in the class that n's class points to.
  auto ObjectsIn = [&](unsigned Loc) {
    BitVector Set(NumObjects);
    if (U.hasPointee(Loc)) {
      unsigned Target = U.pointee(Loc);
      for (unsigned O = 0; O < NumObjects; ++O)
        if (U.find(NumNodes + O) == Target)
          Set.set(O);
    }
    return Set;
  };
  for (unsigned N = 0; N < NumNodes; ++N)
    SteensgaardSets.push_back(ObjectsIn(N));
  for (unsigned O = 0; O < NumObjects; ++O)
    SteensgaardContents.push_back(ObjectsIn(NumNodes + O));
}

//===----------------------------------------------------------------------===//
// Queries and printing (section 7)
//===----------------------------------------------------------------------===//

PointsTo::PointsTo(Module &M) : Mod(&M) {
  ConstraintBuilder(*this).build(M);
  solveAndersen();
  solveSteensgaard();
}

const BitVector *PointsTo::pointsTo(const Value *V, Solver S) const {
  auto It = NodeIds.find(V);
  if (It == NodeIds.end())
    return nullptr;
  return S == Andersen ? &AndersenSets[It->second]
                       : &SteensgaardSets[It->second];
}

bool PointsTo::mayAlias(const Value *A, const Value *B, Solver S) const {
  const BitVector *PA = pointsTo(A, S), *PB = pointsTo(B, S);
  if (!PA || !PB)
    return true;
  return PA->anyCommon(*PB);
}

bool PointsTo::invalidate(Module &, const PreservedAnalyses &PA,
                          ModuleAnalysisManager::Invalidator &) {
  // Section 7: only when a pass abandons it explicitly, as LLVM's GlobalsAA.
  return !PA.getChecker<PointsToAnalysis>().preservedWhenStateless();
}

void PointsTo::printSet(raw_ostream &OS, const BitVector &Set) const {
  OS << '{';
  bool First = true;
  for (unsigned O : Set.set_bits()) {
    OS << (First ? "" : ", ");
    First = false;
    if (Objects[O])
      Objects[O]->printAsOperand(OS, /*PrintType=*/false);
    else
      OS << "external";
  }
  OS << '}';
}

void PointsTo::print(raw_ostream &OS) const {
  // Andersen's set, then Steensgaard's if it is larger.
  auto Sets = [&](const BitVector &A, const BitVector &S) {
    printSet(OS, A);
    if (S != A) {
      OS << "  steensgaard ";
      printSet(OS, S);
    }
    OS << '\n';
  };
  for (const Function &F : *Mod) {
    if (F.isDeclaration())
      continue;
    OS << "function @" << F.getName() << ":\n";
    auto Line = [&](const Value &V) {
      auto It = NodeIds.find(&V);
      if (It == NodeIds.end())
        return;
      OS << "  ";
      V.printAsOperand(OS, /*PrintType=*/false);
      OS << ": ";
      Sets(AndersenSets[It->second], SteensgaardSets[It->second]);
    };
    for (const Argument &A : F.args())
      Line(A);
    for (const BasicBlock &BB : F)
      for (const Instruction &I : BB)
        Line(I);
  }
  // What memory holds: the pointers stored in each object.
  OS << "memory:\n";
  for (unsigned O = 0; O < Objects.size(); ++O) {
    if (AndersenContents[O].none() && SteensgaardContents[O].none())
      continue;
    OS << "  *";
    if (Objects[O])
      Objects[O]->printAsOperand(OS, /*PrintType=*/false);
    else
      OS << "external";
    OS << ": ";
    Sets(AndersenContents[O], SteensgaardContents[O]);
  }
}

AnalysisKey PointsToAnalysis::Key;

PointsTo PointsToAnalysis::run(Module &M, ModuleAnalysisManager &) {
  return PointsTo(M);
}

PreservedAnalyses PointsToPrinterPass::run(Module &M,
                                           ModuleAnalysisManager &MAM) {
  OS << "Points-to sets (Andersen, then Steensgaard where coarser):\n";
  MAM.getResult<PointsToAnalysis>(M).print(OS);
  return PreservedAnalyses::all();
}

} // namespace compalgo
