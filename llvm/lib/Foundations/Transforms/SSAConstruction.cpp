//===- SSAConstruction.cpp - SSA construction (mem2reg) -------------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// SSA construction for promotable allocas. The explanation of the algorithm,
// with a worked example, is in
// include/CompAlgo/Foundations/Transforms/SSAConstruction.h;
// the section numbers below refer to it.
//
// The pass uses our own dominator tree (DomTreeAnalysis) and dominance
// frontiers (CytronDominanceFrontierAnalysis). In builds with assertions
// enabled, the result is checked by LLVM's IR verifier and, for pruned SSA,
// its phi placement is compared with LLVM's own mem2reg.
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Foundations/Transforms/SSAConstruction.h"
#include "CompAlgo/Foundations/Analysis/DomTree.h"
#include "CompAlgo/Foundations/Analysis/DominanceFrontierCytron.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Support/raw_ostream.h"

#ifndef NDEBUG
#include "llvm/IR/Dominators.h"
#include "llvm/IR/Module.h"
#include "llvm/Transforms/Utils/Cloning.h"
#include "llvm/Transforms/Utils/PromoteMemToReg.h"
#include <set>
#include <string>
#include <utility>
#endif

using namespace llvm;

namespace compalgo {

namespace {

/// One promotable alloca, i.e. one source variable.
struct Variable {
  AllocaInst *Alloca;
  /// Reachable blocks that store to the variable: its definitions.
  SmallPtrSet<BasicBlock *, 8> DefBlocks;
  /// Pruned SSA only: blocks where the variable is live on entry.
  SmallPtrSet<BasicBlock *, 8> LiveInBlocks;
  /// For naming phis like LLVM does: s.0, s.1, ...
  unsigned NextPhiNumber = 0;
};

class SSABuilder {
public:
  SSABuilder(Function &F, const DomTree<BasicBlock *> &DT,
             const CytronDominanceFrontier<Function *> &DF, bool Pruned)
      : F(F), DT(DT), DF(DF), Pruned(Pruned) {
    findPromotableAllocas();
  }

  ArrayRef<Variable> variables() const { return Vars; }

  /// Runs the two steps of the algorithm and removes the allocas.
  void run() {
    for (unsigned V = 0; V < Vars.size(); ++V) {
      if (Pruned)
        computeLiveInBlocks(Vars[V]);
      placePhis(V);
    }
    rename();
    cleanUpUnreachable();
    for (Variable &Var : Vars)
      Var.Alloca->eraseFromParent();
  }

private:
  //===--------------------------------------------------------------------===//
  // Section 2: which allocas can be promoted.
  //===--------------------------------------------------------------------===//

  /// A single-value alloca used only by non-volatile loads of, and stores
  /// to, exactly its type. Anything else (a call, pointer arithmetic, the
  /// address being stored somewhere) lets the address escape.
  static bool isPromotable(const AllocaInst *AI) {
    if (AI->isArrayAllocation())
      return false;
    Type *Ty = AI->getAllocatedType();
    for (const User *U : AI->users()) {
      if (const auto *LI = dyn_cast<LoadInst>(U)) {
        if (LI->isVolatile() || LI->getType() != Ty)
          return false;
        continue;
      }
      if (const auto *SI = dyn_cast<StoreInst>(U)) {
        // Only stores *into* the alloca; storing its address lets it escape.
        if (SI->isVolatile() || SI->getValueOperand() == AI ||
            SI->getValueOperand()->getType() != Ty)
          return false;
        continue;
      }
      return false;
    }
    return true;
  }

  void findPromotableAllocas() {
    for (Instruction &I : F.getEntryBlock()) {
      auto *AI = dyn_cast<AllocaInst>(&I);
      if (!AI || !isPromotable(AI))
        continue;
      VarIndex[AI] = Vars.size();
      Variable &Var = Vars.emplace_back();
      Var.Alloca = AI;
      for (User *U : AI->users())
        if (auto *SI = dyn_cast<StoreInst>(U))
          if (DT.contains(SI->getParent()))
            Var.DefBlocks.insert(SI->getParent());
    }
  }

  /// The variable that I loads or stores, if I accesses a promoted alloca.
  /// Returns -1 otherwise.
  int variableAccessedBy(const Instruction &I) const {
    const Value *Ptr = nullptr;
    if (const auto *LI = dyn_cast<LoadInst>(&I))
      Ptr = LI->getPointerOperand();
    else if (const auto *SI = dyn_cast<StoreInst>(&I))
      Ptr = SI->getPointerOperand();
    auto It = Ptr ? VarIndex.find(dyn_cast<AllocaInst>(Ptr)) : VarIndex.end();
    return It == VarIndex.end() ? -1 : int(It->second);
  }

  //===--------------------------------------------------------------------===//
  // Section 4: liveness, for pruned SSA.
  //===--------------------------------------------------------------------===//

  /// True if B reads Var before writing it, i.e. the value Var has when
  /// entering B is used.
  bool readsBeforeWrite(BasicBlock *B, const Variable &Var) const {
    unsigned V = VarIndex.lookup(Var.Alloca);
    for (Instruction &I : *B)
      if (variableAccessedBy(I) == int(V))
        return isa<LoadInst>(I);
    return false;
  }

  /// LiveIn = blocks that read Var before writing it; then, backwards, every
  /// predecessor that does not write Var.
  void computeLiveInBlocks(Variable &Var) {
    SmallVector<BasicBlock *, 16> Worklist;
    for (User *U : Var.Alloca->users()) {
      BasicBlock *B = cast<Instruction>(U)->getParent();
      if (isa<LoadInst>(U) && DT.contains(B) && readsBeforeWrite(B, Var) &&
          Var.LiveInBlocks.insert(B).second)
        Worklist.push_back(B);
    }
    while (!Worklist.empty()) {
      BasicBlock *B = Worklist.pop_back_val();
      for (BasicBlock *P : predecessors(B)) {
        // A block that writes Var overwrites whatever came in, so liveness
        // stops there (unless it also reads first; then it is already in).
        if (!DT.contains(P) || Var.DefBlocks.contains(P))
          continue;
        if (Var.LiveInBlocks.insert(P).second)
          Worklist.push_back(P);
      }
    }
  }

  //===--------------------------------------------------------------------===//
  // Section 3: placing phis at the iterated dominance frontier.
  //===--------------------------------------------------------------------===//

  void placePhis(unsigned V) {
    Variable &Var = Vars[V];
    SmallPtrSet<BasicBlock *, 8> PhiBlocks;
    SmallPtrSet<BasicBlock *, 8> EverOnWorklist(Var.DefBlocks.begin(),
                                                Var.DefBlocks.end());
    SmallVector<BasicBlock *, 16> Worklist(Var.DefBlocks.begin(),
                                           Var.DefBlocks.end());
    while (!Worklist.empty()) {
      BasicBlock *X = Worklist.pop_back_val();
      for (BasicBlock *Y : DF.frontier(X)) {
        if (PhiBlocks.contains(Y))
          continue;
        // Pruned SSA: no phi where Var is dead; such a Y is not a new
        // definition either, so it does not go on the worklist.
        if (Pruned && !Var.LiveInBlocks.contains(Y))
          continue;
        PhiBlocks.insert(Y);
        // The phi is a new definition of Var in Y (section 3).
        if (EverOnWorklist.insert(Y).second)
          Worklist.push_back(Y);
      }
    }

    // Create the phis in reverse postorder, so their names (s.0, s.1, ...)
    // do not depend on the order the worklist happened to visit blocks in.
    // Operands are added during renaming.
    for (BasicBlock *B : DT.nodesInRPO()) {
      if (!PhiBlocks.contains(B))
        continue;
      PHINode *Phi = PHINode::Create(
          Var.Alloca->getAllocatedType(), pred_size(B),
          Var.Alloca->getName() + "." + Twine(Var.NextPhiNumber++),
          B->getFirstNonPHIIt());
      PhisInBlock[B].push_back({V, Phi});
    }
  }

  /// The phis we placed in B, with the variable each one is for.
  ArrayRef<std::pair<unsigned, PHINode *>> phisIn(BasicBlock *B) const {
    auto It = PhisInBlock.find(B);
    if (It == PhisInBlock.end())
      return {};
    return It->second;
  }

  //===--------------------------------------------------------------------===//
  // Section 5: renaming, by a walk of the dominator tree.
  //===--------------------------------------------------------------------===//

  void rename() {
    // One stack of values per variable; the top is its current value. At
    // the bottom: undef, the value of a variable read before any write.
    SmallVector<SmallVector<Value *, 8>, 8> Values;
    for (const Variable &Var : Vars)
      Values.push_back({UndefValue::get(Var.Alloca->getAllocatedType())});

    /// The walk is inside block B; its first NextChild dominator tree
    /// children are done; Pushed lists the variables B pushed a value for.
    struct StackFrame {
      BasicBlock *B;
      unsigned NextChild;
      SmallVector<unsigned, 4> Pushed;
    };
    SmallVector<StackFrame, 16> Stack;

    auto Enter = [&](BasicBlock *B) {
      StackFrame Frame{B, 0, {}};

      // B's phis are the newest definitions at B's start.
      for (auto [V, Phi] : phisIn(B)) {
        Values[V].push_back(Phi);
        Frame.Pushed.push_back(V);
      }

      // Loads read the current value; stores define a new one.
      for (Instruction &I : make_early_inc_range(*B)) {
        int V = variableAccessedBy(I);
        if (V < 0)
          continue;
        if (auto *LI = dyn_cast<LoadInst>(&I)) {
          LI->replaceAllUsesWith(Values[V].back());
        } else {
          Values[V].push_back(cast<StoreInst>(I).getValueOperand());
          Frame.Pushed.push_back(V);
        }
        I.eraseFromParent();
      }

      // Give the phis of B's successors their operand for the edge from B,
      // once per edge (a switch can jump to the same successor twice).
      for (BasicBlock *S : successors(B))
        for (auto [V, Phi] : phisIn(S))
          Phi->addIncoming(Values[V].back(), B);

      Stack.push_back(std::move(Frame));
    };

    // Undo B's definitions, restoring the values B's dominator had.
    auto Leave = [&]() {
      for (unsigned V : Stack.back().Pushed)
        Values[V].pop_back();
      Stack.pop_back();
    };

    Enter(DT.getRoot());
    while (!Stack.empty()) {
      StackFrame &Top = Stack.back();
      ArrayRef<BasicBlock *> Children = DT.children(Top.B);
      if (Top.NextChild == Children.size()) {
        Leave();
        continue;
      }
      // Advance before Enter, which may move Stack's elements and so
      // invalidate `Top` (as in DFSOrder.h).
      BasicBlock *Child = Children[Top.NextChild];
      ++Top.NextChild;
      Enter(Child);
    }
  }

  /// Section 5, the details for unreachable code: phis get poison for edges
  /// from unreachable predecessors, loads in unreachable blocks are replaced
  /// by poison, and their stores are deleted.
  void cleanUpUnreachable() {
    for (auto &[B, Phis] : PhisInBlock)
      for (BasicBlock *P : predecessors(B))
        if (!DT.contains(P))
          for (auto [V, Phi] : Phis)
            Phi->addIncoming(PoisonValue::get(Phi->getType()), P);

    for (Variable &Var : Vars) {
      for (User *U : make_early_inc_range(Var.Alloca->users())) {
        auto *I = cast<Instruction>(U);
        if (isa<LoadInst>(I))
          I->replaceAllUsesWith(PoisonValue::get(I->getType()));
        I->eraseFromParent();
      }
    }
  }

  Function &F;
  const DomTree<BasicBlock *> &DT;
  const CytronDominanceFrontier<Function *> &DF;
  bool Pruned;

  SmallVector<Variable, 8> Vars;
  DenseMap<const AllocaInst *, unsigned> VarIndex;
  DenseMap<BasicBlock *, SmallVector<std::pair<unsigned, PHINode *>, 2>>
      PhisInBlock;
};

} // namespace

#ifndef NDEBUG
//===----------------------------------------------------------------------===//
// Self-check against LLVM's mem2reg (pruned SSA only).
//===----------------------------------------------------------------------===//

/// A phi placement: (index of the block in the function, variable name).
using PhiPlacement = std::set<std::pair<unsigned, std::string>>;

/// The variable a phi named like "s.0" (or uniqued, like "s.01") is for.
static std::string variableOfPhi(const PHINode &Phi) {
  return Phi.getName().rsplit('.').first.str();
}

static PhiPlacement collectPhis(Function &F) {
  PhiPlacement Phis;
  unsigned Index = 0;
  for (BasicBlock &B : F) {
    for (PHINode &Phi : B.phis())
      Phis.insert({Index, variableOfPhi(Phi)});
    ++Index;
  }
  return Phis;
}

/// Runs LLVM's own promotion (PromoteMemToReg, the core of mem2reg) on the
/// same allocas, in a copy of the module, and returns where it put phis.
static PhiPlacement phisPlacedByLLVM(Function &F,
                                     ArrayRef<Variable> Variables) {
  ValueToValueMapTy VMap;
  std::unique_ptr<Module> Copy = CloneModule(*F.getParent(), VMap);
  auto *FCopy = cast<Function>(VMap[&F]);
  SmallVector<AllocaInst *, 8> Allocas;
  for (const Variable &Var : Variables)
    Allocas.push_back(cast<AllocaInst>(VMap[Var.Alloca]));
  DominatorTree DTCopy(*FCopy);
  PromoteMemToReg(Allocas, DTCopy);
  return collectPhis(*FCopy);
}

/// The phi names identify variables only if every alloca has its own name.
static bool variablesHaveUniqueNames(ArrayRef<Variable> Variables) {
  std::set<std::string> Names;
  for (const Variable &Var : Variables)
    if (!Var.Alloca->hasName() ||
        !Names.insert(Var.Alloca->getName().str()).second)
      return false;
  return true;
}

/// LLVM's mem2reg builds pruned SSA too, then also deletes phis whose
/// incoming values are all the same (or undef). So: every phi LLVM placed
/// must be one of ours, and each of ours that LLVM does not have must be
/// such a trivial phi.
static void compareWithLLVM(Function &F, const PhiPlacement &LLVMPhis) {
  PhiPlacement OurPhis = collectPhis(F);
  for (const auto &Placement : LLVMPhis)
    assert(OurPhis.count(Placement) &&
           "LLVM's mem2reg placed a phi that we did not");
  unsigned Index = 0;
  for (BasicBlock &B : F) {
    for (PHINode &Phi : B.phis())
      assert((LLVMPhis.count({Index, variableOfPhi(Phi)}) ||
              Phi.hasConstantOrUndefValue()) &&
             "we placed a non-trivial phi that LLVM's mem2reg did not");
    ++Index;
  }
}
#endif

PreservedAnalyses SSAConstructionPass::run(Function &F,
                                           FunctionAnalysisManager &FAM) {
  if (F.isDeclaration())
    return PreservedAnalyses::all();

  auto &DT = FAM.getResult<DomTreeAnalysis>(F);
  auto &DF = FAM.getResult<CytronDominanceFrontierAnalysis>(F);
  SSABuilder Builder(F, DT, DF, Pruned);
  if (Builder.variables().empty())
    return PreservedAnalyses::all();

#ifndef NDEBUG
  // Ask LLVM where it would put phis, before we change the function.
  bool CompareWithLLVM =
      Pruned && variablesHaveUniqueNames(Builder.variables());
  PhiPlacement LLVMPhis;
  if (CompareWithLLVM)
    LLVMPhis = phisPlacedByLLVM(F, Builder.variables());
#endif

  Builder.run();

#ifndef NDEBUG
  assert(!verifyFunction(F, &errs()) && "SSA construction broke the IR");
  if (CompareWithLLVM)
    compareWithLLVM(F, LLVMPhis);
#endif

  // Only instructions changed; the CFG (blocks and edges) did not.
  PreservedAnalyses PA;
  PA.preserveSet<CFGAnalyses>();
  return PA;
}

} // namespace compalgo
