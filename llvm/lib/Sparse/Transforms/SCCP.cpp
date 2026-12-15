//===- SCCP.cpp - Sparse conditional constant propagation -----------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Wegman-Zadeck SCCP. The explanation, with a worked example, is in
// include/CompAlgo/Sparse/Transforms/SCCP.h; the section numbers below
// refer to it.
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes=sparse-cond-const-prop \
//         -S test.ll
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Sparse/Transforms/SCCP.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/Analysis/ConstantFolding.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/Transforms/Utils/Local.h"
#include <utility>

#ifndef NDEBUG
#include "llvm/IR/Verifier.h"
#include "llvm/Support/raw_ostream.h"
#endif

using namespace llvm;

namespace compalgo {

namespace {

/// A lattice value (section 1).
struct LatticeValue {
  enum Kind { Unknown, Const, Overdefined };
  Kind K = Unknown;
  Constant *C = nullptr; // Set iff K == Const.

  static LatticeValue overdefined() { return {Overdefined, nullptr}; }
  static LatticeValue constant(Constant *C) { return {Const, C}; }

  bool operator==(const LatticeValue &O) const { return K == O.K && C == O.C; }
  bool operator!=(const LatticeValue &O) const { return !(*this == O); }
};

/// Section 1: the meet.
LatticeValue meet(LatticeValue A, LatticeValue B) {
  if (A.K == LatticeValue::Unknown)
    return B;
  if (B.K == LatticeValue::Unknown)
    return A;
  if (A == B)
    return A; // The same constant, or both overdefined.
  return LatticeValue::overdefined();
}

using Edge = std::pair<BasicBlock *, BasicBlock *>;

/// The solver of section 4.
class Solver {
public:
  Solver(Function &F) : DL(F.getDataLayout()) {
    markBlockExecutable(&F.getEntryBlock());
    while (!CFGWorklist.empty() || !SSAWorklist.empty()) {
      while (!CFGWorklist.empty()) {
        auto [From, To] = CFGWorklist.pop_back_val();
        if (!isExecutable(To)) {
          markBlockExecutable(To);
        } else {
          // A new input for the phis of a block already evaluated.
          for (PHINode &Phi : To->phis())
            visit(Phi);
        }
      }
      while (!SSAWorklist.empty()) {
        Instruction *I = SSAWorklist.pop_back_val();
        for (User *U : I->users())
          if (auto *UI = dyn_cast<Instruction>(U))
            if (isExecutable(UI->getParent()))
              visit(*UI);
      }
    }
  }

  /// The state of a value. Constants are themselves (undef and poison
  /// count as overdefined, section 9); arguments are overdefined.
  LatticeValue get(Value *V) const {
    if (auto *C = dyn_cast<Constant>(V))
      return isa<UndefValue>(C) ? LatticeValue::overdefined()
                                : LatticeValue::constant(C);
    if (!isa<Instruction>(V))
      return LatticeValue::overdefined();
    return State.lookup(V); // Unknown if never set.
  }

  bool isExecutable(const BasicBlock *BB) const {
    return Executable.contains(BB);
  }
  bool isExecutable(BasicBlock *From, BasicBlock *To) const {
    return ExecutableEdges.contains({From, To});
  }

  /// What evaluating \p I gives with the current states (section 4).
  /// Terminators have no value; they are evaluated by feasibleSuccessors.
  LatticeValue evaluate(Instruction &I) const {
    if (auto *Phi = dyn_cast<PHINode>(&I)) {
      LatticeValue Result;
      for (unsigned K = 0, E = Phi->getNumIncomingValues(); K != E; ++K)
        if (isExecutable(Phi->getIncomingBlock(K), Phi->getParent()))
          Result = meet(Result, get(Phi->getIncomingValue(K)));
      return Result;
    }
    if (!isa<BinaryOperator>(I) && !isa<UnaryOperator>(I) &&
        !isa<CastInst>(I) && !isa<CmpInst>(I) && !isa<SelectInst>(I))
      return LatticeValue::overdefined(); // A call, load, alloca, ...

    // Overdefined if any operand is; unknown if any is; else fold.
    SmallVector<Constant *, 3> Ops;
    bool AnyUnknown = false;
    for (Value *Op : I.operands()) {
      LatticeValue L = get(Op);
      if (L.K == LatticeValue::Overdefined)
        return L;
      AnyUnknown |= L.K == LatticeValue::Unknown;
      Ops.push_back(L.C);
    }
    if (AnyUnknown)
      return {};
    Constant *C = isa<CmpInst>(I)
                      ? ConstantFoldCompareInstOperands(
                            cast<CmpInst>(I).getPredicate(), Ops[0], Ops[1], DL)
                      : ConstantFoldInstOperands(&I, Ops, DL);
    // The folder may fail, or give undef or poison (e.g. a shift by too
    // much): overdefined.
    if (!C || isa<UndefValue>(C))
      return LatticeValue::overdefined();
    return LatticeValue::constant(C);
  }

  /// The successors terminator \p T can go to, with the current states
  /// (section 3).
  SmallVector<BasicBlock *, 2> feasibleSuccessors(Instruction &T) const {
    SmallVector<BasicBlock *, 2> All(successors(T.getParent()));
    Value *Cond = nullptr;
    if (auto *Br = dyn_cast<CondBrInst>(&T))
      Cond = Br->getCondition();
    else if (auto *SI = dyn_cast<SwitchInst>(&T))
      Cond = SI->getCondition();
    else
      return All; // Unconditional br, ret, ...

    LatticeValue L = get(Cond);
    if (L.K == LatticeValue::Unknown)
      return {}; // Not decided yet.
    auto *CI =
        L.K == LatticeValue::Const ? dyn_cast<ConstantInt>(L.C) : nullptr;
    if (!CI)
      return All; // Overdefined (or a constant we cannot read): any way.
    if (auto *Br = dyn_cast<CondBrInst>(&T))
      return {Br->getSuccessor(CI->isOne() ? 0 : 1)}; // 0 is the true edge.
    return {cast<SwitchInst>(T).findCaseValue(CI)->getCaseSuccessor()};
  }

private:
  void markBlockExecutable(BasicBlock *BB) {
    Executable.insert(BB);
    for (Instruction &I : *BB)
      visit(I);
  }

  /// Evaluates \p I and queues what its change affects.
  void visit(Instruction &I) {
    if (I.isTerminator()) {
      for (BasicBlock *Succ : feasibleSuccessors(I))
        if (ExecutableEdges.insert({I.getParent(), Succ}).second)
          CFGWorklist.push_back({I.getParent(), Succ});
      return;
    }
    if (I.getType()->isVoidTy())
      return; // A store or a void call: no value to track.
    LatticeValue New = evaluate(I);
    LatticeValue &Old = State[&I];
    if (New == Old)
      return;
    // Section 1: values only move down. A move up would mean a bug.
    assert(meet(Old, New) == New && "lattice value moved up");
    Old = New;
    SSAWorklist.push_back(&I);
  }

  const DataLayout &DL;
  DenseMap<const Value *, LatticeValue> State;
  DenseSet<const BasicBlock *> Executable;
  DenseSet<Edge> ExecutableEdges;
  SmallVector<Edge, 16> CFGWorklist;
  SmallVector<Instruction *, 32> SSAWorklist;
};

#ifndef NDEBUG
/// Self-check, run on every test in builds with assertions enabled, before
/// the IR changes: the solution must be a fixed point. Re-evaluating any
/// instruction in an executable block must give its recorded state, and
/// every successor its terminator can go to must be reached by an
/// executable edge. A value or edge the worklists forgot to revisit shows
/// up here. Also, no value in executable code may be left unknown: its
/// definition dominates it, so it was evaluated with known operands.
void verifyFixedPoint(Function &F, const Solver &S) {
  for (BasicBlock &BB : F) {
    if (!S.isExecutable(&BB))
      continue;
    for (Instruction &I : BB) {
      if (I.isTerminator()) {
        for (BasicBlock *Succ : S.feasibleSuccessors(I))
          assert(S.isExecutable(&BB, Succ) &&
                 "SCCP stopped before a feasible edge was marked");
        continue;
      }
      if (I.getType()->isVoidTy())
        continue;
      assert(S.evaluate(I) == S.get(&I) && "SCCP stopped before a fixed point");
      assert(S.get(&I).K != LatticeValue::Unknown &&
             "a value in executable code is still unknown");
    }
  }
}
#endif

/// Section 8: replaces the br or switch ending \p BB by a jump to \p Target,
/// removing the phi entries of the other edges (one per edge, so a switch
/// with two cases to the same block loses both).
void foldBranch(BasicBlock *BB, BasicBlock *Target) {
  Instruction *Term = BB->getTerminator();
  bool Kept = false;
  for (BasicBlock *Succ : successors(BB)) {
    if (Succ == Target && !Kept) {
      Kept = true;
      continue;
    }
    Succ->removePredecessor(BB, /*KeepOneInputPHIs=*/true);
  }
  UncondBrInst::Create(Target, Term->getIterator());
  Term->eraseFromParent();
}

} // namespace

PreservedAnalyses SCCPPass::run(Function &F, FunctionAnalysisManager &) {
  if (F.isDeclaration())
    return PreservedAnalyses::all();

  Solver S(F);
#ifndef NDEBUG
  verifyFixedPoint(F, S);
#endif

  // Section 8. First the branches with a constant condition: in an
  // executable block, exactly one successor is feasible.
  bool Changed = false;
  for (BasicBlock &BB : F) {
    if (!S.isExecutable(&BB))
      continue;
    Instruction *Term = BB.getTerminator();
    if (!isa<CondBrInst>(Term) && !isa<SwitchInst>(Term))
      continue;
    SmallVector<BasicBlock *, 2> Feasible = S.feasibleSuccessors(*Term);
    if (Feasible.size() == 1 && Term->getNumSuccessors() > 1) {
      foldBranch(&BB, Feasible.front());
      Changed = true;
    }
  }

  // Then the constant values, in executable blocks. Uses in blocks that
  // never ran are replaced too; those blocks go next.
  SmallVector<Instruction *, 16> Folded;
  for (BasicBlock &BB : F) {
    if (!S.isExecutable(&BB))
      continue;
    for (Instruction &I : BB) {
      LatticeValue L = S.get(&I);
      if (L.K == LatticeValue::Const && !I.getType()->isVoidTy()) {
        I.replaceAllUsesWith(L.C);
        Folded.push_back(&I);
      }
    }
  }
  for (Instruction *I : Folded)
    I->eraseFromParent(); // Only side-effect-free kinds get constants.
  Changed |= !Folded.empty();

  // Finally the blocks that never became executable: no executable edge
  // led to them, and the branches that could have are now jumps.
  Changed |= removeUnreachableBlocks(F);

#ifndef NDEBUG
  assert(!verifyFunction(F, &errs()) && "SCCP produced invalid IR");
#endif
  return Changed ? PreservedAnalyses::none() : PreservedAnalyses::all();
}

} // namespace compalgo
