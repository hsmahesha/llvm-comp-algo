//===- LazyCodeMotion.cpp - Partial redundancy elimination ----------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Lazy code motion. The explanation, with the equations and a worked
// example, is in include/CompAlgo/Redundancy/Transforms/LazyCodeMotion.h;
// the section numbers below refer to it.
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes=lazy-code-motion -S test.ll
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Redundancy/Transforms/LazyCodeMotion.h"
#include "CompAlgo/Dataflow/Analysis/AvailableExprs.h"
#include "CompAlgo/Dataflow/Analysis/DataflowFramework.h"
#include "CompAlgo/Dataflow/Analysis/Expressions.h"
#include "CompAlgo/Dataflow/Analysis/VeryBusyExprs.h"
#include "CompAlgo/Foundations/Transforms/SSAConstruction.h"
#include "llvm/ADT/BitVector.h"
#include "llvm/ADT/DepthFirstIterator.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/DataLayout.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/Transforms/Utils/BasicBlockUtils.h"

#ifndef NDEBUG
#include "llvm/IR/Verifier.h"
#include "llvm/Support/raw_ostream.h"
#endif

using namespace llvm;

namespace compalgo {

namespace {

using Edge = DataflowProblem::Edge;

/// The LCM equations (sections 3 and 4) for one function: what to insert
/// on which edge, and what to delete in which block.
struct Placement {
  SmallVector<std::pair<Edge, BitVector>, 8> Insert;
  DenseMap<const BasicBlock *, BitVector> Delete;
  /// UEExpr(B): computed in B before an operand is defined there.
  DenseMap<const BasicBlock *, BitVector> UEExpr;
};

/// The reachable blocks, in function order. The layer 2 analyses only
/// describe these.
SmallVector<BasicBlock *, 16> reachableBlocks(Function &F) {
  SmallPtrSet<BasicBlock *, 16> Reachable(llvm::from_range,
                                          depth_first(&F.getEntryBlock()));
  SmallVector<BasicBlock *, 16> Blocks;
  for (BasicBlock &BB : F)
    if (Reachable.contains(&BB))
      Blocks.push_back(&BB);
  return Blocks;
}

/// True if instruction \p Expr has an operand defined in \p BB (section 5:
/// on SSA, that is what "BB kills Expr" means).
bool definesAnOperand(const BasicBlock *BB, const Instruction *Expr) {
  return any_of(Expr->operands(), [BB](const Value *Op) {
    auto *I = dyn_cast<Instruction>(Op);
    return I && I->getParent() == BB;
  });
}

Placement computePlacement(Function &F, ArrayRef<BasicBlock *> Blocks,
                           const ExpressionTable &T, const BitVector &Movable,
                           const AvailableExprs &Avail,
                           const VeryBusyExprs &Ant) {
  unsigned N = Movable.size();
  Placement P;

  // Local facts: Kill(B) and UEExpr(B).
  DenseMap<const BasicBlock *, BitVector> Kill;
  for (BasicBlock *BB : Blocks) {
    BitVector &K = Kill[BB];
    K.resize(N);
    for (unsigned E : Movable.set_bits())
      if (definesAnOperand(BB, T.expressions()[E]))
        K.set(E);
    BitVector &UE = P.UEExpr[BB];
    UE.resize(N);
    for (Instruction &I : *BB) {
      int E = T.numberOf(&I);
      if (E >= 0 && Movable.test(E) && !K.test(E))
        UE.set(E);
    }
  }

  // Section 3: Earliest, on every edge.
  DenseMap<Edge, BitVector> Earliest;
  for (BasicBlock *I : Blocks) {
    BitVector NotTransparentOrNotAnt = Ant.veryBusyOut(I);
    NotTransparentOrNotAnt.flip();
    NotTransparentOrNotAnt |= Kill[I];
    for (BasicBlock *J : successors(I)) {
      BitVector E = Ant.veryBusyIn(J);
      E.reset(Avail.availableOut(I));
      E &= NotTransparentOrNotAnt;
      E &= Movable;
      Earliest[{I, J}] = E;
    }
  }

  // Section 4: Later, with the layer 2 framework. Out(i) is
  // LaterIn(i) & !UEExpr(i); the solver adds EdgeGen = Earliest on each
  // edge and intersects over the predecessors, giving LaterIn.
  DataflowProblem LaterProblem;
  LaterProblem.Direction = DataflowDirection::Forward;
  LaterProblem.Meet = MeetOperator::Intersection;
  LaterProblem.NumFacts = N;
  LaterProblem.Boundary = Ant.veryBusyIn(&F.getEntryBlock()); // Virtual edge.
  LaterProblem.Boundary &= Movable;
  for (BasicBlock &BB : F) {
    LaterProblem.Gen[&BB] = BitVector(N);
    auto It = P.UEExpr.find(&BB);
    LaterProblem.Kill[&BB] = It == P.UEExpr.end() ? BitVector(N) : It->second;
  }
  LaterProblem.EdgeGen = Earliest;
  DataflowResult Later = solveDataflow(F, LaterProblem);

  // Insert(i,j) = Later(i,j) & !LaterIn(j); Delete(k) = UEExpr(k) &
  // !LaterIn(k).
  for (auto &[E, EarliestIJ] : Earliest) {
    auto [I, J] = E;
    BitVector Ins = Later.Out.at(I);
    Ins |= EarliestIJ;
    Ins.reset(Later.In.at(J));
    if (Ins.none())
      continue;
    // Section 2: every insertion must be anticipated.
    assert(!Ins.test(Ant.veryBusyIn(J)) && "an insertion is not safe");
    P.Insert.push_back({E, Ins});
  }
  for (BasicBlock *BB : Blocks) {
    BitVector D = P.UEExpr[BB];
    D.reset(Later.In.at(BB));
    P.Delete[BB] = D;
  }
  return P;
}

#ifndef NDEBUG
/// Self-check (section 5): before promotion, every load of a temporary must
/// come after a store to it on every path, or SSA construction would
/// silently read undef. "Definitely assigned" is a forward must problem.
void checkTemporariesAssigned(Function &F, ArrayRef<AllocaInst *> Temps) {
  DenseMap<const Value *, unsigned> Index;
  for (unsigned K = 0; K != Temps.size(); ++K)
    Index[Temps[K]] = K;
  auto TempOf = [&](const Value *Ptr) -> int {
    auto It = Index.find(Ptr);
    return It == Index.end() ? -1 : static_cast<int>(It->second);
  };

  DataflowProblem P;
  P.Direction = DataflowDirection::Forward;
  P.Meet = MeetOperator::Intersection;
  P.NumFacts = Temps.size();
  P.Boundary = BitVector(Temps.size()); // Nothing assigned on entry.
  for (BasicBlock &BB : F) {
    BitVector Gen(Temps.size());
    for (Instruction &I : BB)
      if (auto *SI = dyn_cast<StoreInst>(&I))
        if (int K = TempOf(SI->getPointerOperand()); K >= 0)
          Gen.set(K);
    P.Gen[&BB] = Gen;
    P.Kill[&BB] = BitVector(Temps.size());
  }
  DataflowResult R = solveDataflow(F, P);

  for (auto &[BB, In] : R.In) {
    BitVector Assigned = In;
    for (const Instruction &I : *BB) {
      if (auto *SI = dyn_cast<StoreInst>(&I)) {
        if (int K = TempOf(SI->getPointerOperand()); K >= 0)
          Assigned.set(K);
      } else if (auto *LI = dyn_cast<LoadInst>(&I)) {
        int K = TempOf(LI->getPointerOperand());
        if (K >= 0 && !Assigned.test(K)) {
          errs() << "LCM: " << *LI << " in %" << BB->getName()
                 << " may read an unassigned temporary\n";
          llvm_unreachable("lazy code motion placed a computation wrongly");
        }
      }
    }
  }
}
#endif

} // namespace

PreservedAnalyses LazyCodeMotionPass::run(Function &F,
                                          FunctionAnalysisManager &FAM) {
  const AvailableExprs &Avail = FAM.getResult<AvailableExprsAnalysis>(F);
  const VeryBusyExprs &Ant = FAM.getResult<VeryBusyExprsAnalysis>(F);
  const ExpressionTable &T = Avail.table();
  assert(T.expressions() == Ant.table().expressions() &&
         "both analyses must number the expressions alike");
  unsigned N = T.expressions().size();

  // Section 9: loads are left alone.
  BitVector Movable(N);
  for (unsigned E = 0; E != N; ++E)
    if (!isa<LoadInst>(T.expressions()[E]))
      Movable.set(E);

  SmallVector<BasicBlock *, 16> Blocks = reachableBlocks(F);
  Placement P = computePlacement(F, Blocks, T, Movable, Avail, Ant);

  // Every computation of each expression, in function order.
  std::vector<SmallVector<Instruction *, 4>> Occurrences(N);
  for (BasicBlock *BB : Blocks)
    for (Instruction &I : *BB)
      if (int E = T.numberOf(&I); E >= 0 && Movable.test(E))
        Occurrences[E].push_back(&I);

  // An expression moves if some computation of it is deleted, or is a
  // second one in its block (locally redundant, section 5).
  BitVector Moves(N);
  for (BasicBlock *BB : Blocks) {
    Moves |= P.Delete[BB];
    BitVector Seen(N);
    for (Instruction &I : *BB)
      if (int E = T.numberOf(&I); E >= 0 && Movable.test(E)) {
        if (Seen.test(E))
          Moves.set(E);
        Seen.set(E);
      }
  }
  if (Moves.none())
    return PreservedAnalyses::all();

  // Section 5: one temporary per expression that moves.
  std::vector<AllocaInst *> Temp(N, nullptr);
  SmallVector<AllocaInst *, 8> Temps;
  BasicBlock::iterator AllocaPt = F.getEntryBlock().getFirstInsertionPt();
  for (unsigned E : Moves.set_bits()) {
    Temp[E] = new AllocaInst(T.expressions()[E]->getType(),
                             F.getDataLayout().getAllocaAddrSpace(), "pre.tmp",
                             AllocaPt);
    Temps.push_back(Temp[E]);
  }

  // Section 5: every copy, inserted or kept, gets only the flags every
  // computation of the expression had. Model[E] is an unattached
  // instruction carrying exactly those; insertions are cloned from it.
  std::vector<Instruction *> Model(N, nullptr);
  for (unsigned E : Moves.set_bits()) {
    Model[E] = Occurrences[E].front()->clone();
    for (Instruction *Other : Occurrences[E])
      Model[E]->andIRFlags(Other);
  }

  // Rewrite the original computations, block by block.
  for (BasicBlock *BB : Blocks) {
    BitVector Kept(N);
    for (Instruction &I : make_early_inc_range(*BB)) {
      int E = T.numberOf(&I);
      if (E < 0 || !Moves.test(E))
        continue;
      bool First = !Kept.test(E);
      bool Deleted = P.UEExpr[BB].test(E) && P.Delete[BB].test(E);
      if (First && !Deleted) {
        // The computation the paths through BB use: keep it, assign t.
        I.andIRFlags(Model[E]);
        new StoreInst(&I, Temp[E], std::next(I.getIterator()));
        Kept.set(E);
        continue;
      }
      // Redundant (Delete, or a second one in the block): read t.
      Kept.set(E);
      auto *Load = new LoadInst(I.getType(), Temp[E], "", I.getIterator());
      Load->takeName(&I);
      I.replaceAllUsesWith(Load);
      I.eraseFromParent();
    }
  }

  // Section 6: the insertions, on edges.
  for (auto &[E, Exprs] : P.Insert) {
    auto *From = const_cast<BasicBlock *>(E.first);
    auto *To = const_cast<BasicBlock *>(E.second);
    BasicBlock::iterator Where;
    if (From->getSingleSuccessor() == To)
      Where = From->getTerminator()->getIterator();
    else if (To->getSinglePredecessor() == From)
      Where = To->getFirstInsertionPt();
    else
      Where = SplitEdge(From, To)->getTerminator()->getIterator();
    for (unsigned X : Exprs.set_bits()) {
      if (!Moves.test(X))
        continue;
      Instruction *Copy = Model[X]->clone();
      Copy->setName("pre");
      Copy->insertBefore(Where);
      new StoreInst(Copy, Temp[X], Where);
    }
  }

  for (Instruction *M : Model)
    if (M)
      M->deleteValue();

#ifndef NDEBUG
  checkTemporariesAssigned(F, Temps);
#endif

  // Section 5: rebuild SSA. The CFG may have changed (split edges), so the
  // cached analyses SSA construction asks for must be recomputed.
  FAM.invalidate(F, PreservedAnalyses::none());
  SSAConstructionPass(/*Pruned=*/true).run(F, FAM);

#ifndef NDEBUG
  assert(!verifyFunction(F, &errs()) && "LCM produced invalid IR");
#endif
  return PreservedAnalyses::none();
}

} // namespace compalgo
