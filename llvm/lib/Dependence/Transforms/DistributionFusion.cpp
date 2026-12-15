//===- DistributionFusion.cpp - Splitting and merging loops ---------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Loop distribution by the SCCs of the dependence graph, and loop fusion
// checked by the dependences of the would-be fused loop. The explanation
// is in include/CompAlgo/Dependence/Transforms/DistributionFusion.h; the
// section numbers below refer to it.
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes=distribute-loops -S test.ll
//   $ opt -load-pass-plugin=CompAlgo.so -passes=fuse-loops -S test.ll
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Dependence/Transforms/DistributionFusion.h"
#include "CompAlgo/Dependence/Analysis/Dependences.h"
#include "CompAlgo/Essentials/Analysis/NaturalLoops.h"
#include "CompAlgo/Foundations/Analysis/SCC.h"
#include "CompAlgo/Loops/Analysis/InductionVariables.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/GraphTraits.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Support/Debug.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Transforms/Utils/BasicBlockUtils.h"
#include "llvm/Transforms/Utils/Cloning.h"
#include "llvm/Transforms/Utils/Local.h"
#include "llvm/Transforms/Utils/ValueMapper.h"

using namespace llvm;

#define DEBUG_TYPE "distribution-fusion"

//===----------------------------------------------------------------------===//
// The dependence graph, for SCCInfo (section 2)
//===----------------------------------------------------------------------===//

namespace {
/// A load or store of the loop, with an edge to each access that must not
/// run before it. The root (I null) has an edge to every access, so that
/// SCCInfo, which starts from one node, sees them all.
struct AccessNode {
  Instruction *I = nullptr;
  unsigned Index = 0; // Program order.
  SmallVector<AccessNode *, 4> Succs;
};
} // namespace

template <> struct llvm::GraphTraits<AccessNode *> {
  using NodeRef = AccessNode *;
  using ChildIteratorType = SmallVectorImpl<AccessNode *>::iterator;
  static NodeRef getEntryNode(AccessNode *N) { return N; }
  static ChildIteratorType child_begin(NodeRef N) { return N->Succs.begin(); }
  static ChildIteratorType child_end(NodeRef N) { return N->Succs.end(); }
};

namespace compalgo {

namespace {

/// Is a value of \p L used after it (section 8)?
bool hasValuesLeaving(const NaturalLoop &L) {
  for (BasicBlock *BB : L.Blocks)
    for (Instruction &I : *BB)
      for (User *U : I.users())
        if (!L.contains(cast<Instruction>(U)->getParent()))
          return true;
  return false;
}

/// The shape both passes need (section 8): innermost, a preheader, one
/// exit block without phis, a known trip count, nothing leaving.
bool hasSimpleShape(const NaturalLoop &L, ArrayRef<unsigned> Children,
                    const NaturalLoops &NL, const InductionVariables &IV) {
  return Children[&L - NL.loops().begin()] == 0 && L.Preheader &&
         L.Latches.size() == 1 && L.Exits.size() == 1 &&
         L.Exits[0]->phis().empty() && IV.getTripCount(L) &&
         !hasValuesLeaving(L);
}

SmallVector<unsigned, 8> countChildren(const NaturalLoops &NL) {
  SmallVector<unsigned, 8> Children(NL.loops().size(), 0);
  for (const NaturalLoop &L : NL.loops())
    if (L.Parent >= 0)
      ++Children[L.Parent];
  return Children;
}

//===----------------------------------------------------------------------===//
// Distribution
//===----------------------------------------------------------------------===//

/// Section 2: the groups of accesses, one per new loop, in order; or fewer
/// than two groups if the loop cannot or need not be split.
SmallVector<SmallVector<Instruction *, 4>, 4>
partition(const NaturalLoop &L, const Dependences &Deps) {
  SmallVector<SmallVector<Instruction *, 4>, 4> Groups;

  // The nodes, in program order (the blocks are in reverse postorder).
  std::vector<AccessNode> Nodes;
  for (BasicBlock *BB : L.Blocks)
    for (Instruction &I : *BB) {
      if (isa<LoadInst>(I) || isa<StoreInst>(I)) {
        bool Simple = isa<LoadInst>(I) ? cast<LoadInst>(I).isSimple()
                                       : cast<StoreInst>(I).isSimple();
        if (!Simple)
          return Groups;
        Nodes.push_back({&I, unsigned(Nodes.size()), {}});
      } else if (I.mayReadOrWriteMemory() || I.mayHaveSideEffects()) {
        return Groups; // A call, a fence...: section 8.
      }
    }
  DenseMap<Instruction *, AccessNode *> NodeOf;
  for (AccessNode &N : Nodes)
    NodeOf[N.I] = &N;

  // Edges for dependences, source to sink.
  for (const Dependence &D : Deps.dependences()) {
    AccessNode *Src = NodeOf.lookup(D.Src), *Sink = NodeOf.lookup(D.Sink);
    if (Src && Sink && !llvm::is_contained(Src->Succs, Sink))
      Src->Succs.push_back(Sink);
  }

  // Section 3: a load and each access using its value, both ways. Walk an
  // access's operands back to the loads they come from.
  for (AccessNode &N : Nodes) {
    SmallVector<Value *, 8> Work(N.I->operands());
    SmallPtrSet<Value *, 8> Seen;
    while (!Work.empty()) {
      auto *I = dyn_cast<Instruction>(Work.pop_back_val());
      if (!I || !L.contains(I->getParent()) || isa<PHINode>(I) ||
          !Seen.insert(I).second)
        continue;
      if (AccessNode *Load = NodeOf.lookup(I)) {
        Load->Succs.push_back(&N);
        N.Succs.push_back(Load);
        continue;
      }
      Work.append(I->op_begin(), I->op_end());
    }
  }

  // The SCCs, from a root that reaches every node.
  AccessNode Root;
  for (AccessNode &N : Nodes)
    Root.Succs.push_back(&N);
  SCCInfo<AccessNode *> Info(&Root);
  SmallVector<SmallVector<AccessNode *, 4>, 4> SCCs;
  DenseMap<AccessNode *, unsigned> SCCOf;
  for (const auto &C : Info.sccs()) {
    if (C.front() == &Root)
      continue;
    for (AccessNode *N : C)
      SCCOf[N] = SCCs.size();
    SCCs.emplace_back(C.begin(), C.end());
  }

  // A topological order of the SCCs (Kahn's algorithm), taking among the
  // ready ones the one that comes first in the program.
  unsigned K = SCCs.size();
  SmallVector<unsigned, 4> InDegree(K, 0), FirstIndex(K, ~0u);
  SmallVector<SmallVector<unsigned, 4>, 4> Succs(K);
  for (AccessNode &N : Nodes) {
    unsigned S = SCCOf[&N];
    FirstIndex[S] = std::min(FirstIndex[S], N.Index);
    for (AccessNode *M : N.Succs) {
      unsigned T = SCCOf[M];
      if (S != T && !llvm::is_contained(Succs[S], T)) {
        Succs[S].push_back(T);
        ++InDegree[T];
      }
    }
  }
  SmallVector<unsigned, 4> Order;
  SmallVector<bool, 4> Done(K, false);
  while (Order.size() < K) {
    unsigned Best = K;
    for (unsigned S = 0; S < K; ++S)
      if (!Done[S] && InDegree[S] == 0 &&
          (Best == K || FirstIndex[S] < FirstIndex[Best]))
        Best = S;
    Done[Best] = true;
    Order.push_back(Best);
    for (unsigned T : Succs[Best])
      --InDegree[T];
  }

  // Section 3: an SCC without a store joins the next one.
  SmallVector<Instruction *, 4> Pending;
  for (unsigned S : Order) {
    for (AccessNode *N : SCCs[S])
      Pending.push_back(N->I);
    if (llvm::any_of(Pending,
                     [](Instruction *I) { return isa<StoreInst>(I); })) {
      Groups.push_back(Pending);
      Pending.clear();
    }
  }
  if (!Pending.empty()) {
    if (Groups.empty())
      return Groups;
    Groups.back().append(Pending.begin(), Pending.end());
  }
  return Groups;
}

/// Section 4: one copy of the loop per group, chained.
void distribute(Function &F, const NaturalLoop &L,
                ArrayRef<SmallVector<Instruction *, 4>> Groups) {
  BasicBlock *Exit = L.Exits[0];
  LLVMContext &Ctx = F.getContext();

  // Copy 0 is the loop itself; the others are clones, all made before the
  // chaining below changes the loop's exit.
  std::vector<ValueToValueMapTy> Maps(Groups.size()); // Not copyable.
  SmallVector<BasicBlock *, 4> Preheaders(Groups.size(), L.Preheader);
  SmallVector<SmallVector<BasicBlock *, 4>, 4> Copies(Groups.size());
  Copies[0].assign(L.Blocks.begin(), L.Blocks.end());
  for (unsigned G = 1; G < Groups.size(); ++G) {
    std::string Suffix = "." + std::to_string(G + 1);
    auto *Preheader = BasicBlock::Create(Ctx, "preheader" + Suffix, &F, Exit);
    for (BasicBlock *BB : L.Blocks) {
      BasicBlock *NewBB = CloneBasicBlock(BB, Maps[G], Suffix, &F);
      NewBB->moveBefore(Exit);
      Maps[G][BB] = NewBB;
      Copies[G].push_back(NewBB);
    }
    remapInstructionsInBlocks(Copies[G], Maps[G]);
    auto *Header = cast<BasicBlock>(Maps[G][L.Header]);
    UncondBrInst::Create(Header, Preheader);
    for (PHINode &Phi : Header->phis())
      Phi.replaceIncomingBlockWith(L.Preheader, Preheader);
    Preheaders[G] = Preheader;
  }
  // Each copy leaves into the next one.
  for (unsigned G = 1; G < Groups.size(); ++G)
    for (BasicBlock *BB : Copies[G - 1])
      BB->getTerminator()->replaceSuccessorWith(Exit, Preheaders[G]);

  // Each copy keeps its own group's accesses only, then loses what is dead.
  // (What to keep is looked up first: erasing from copy 0 drops the erased
  // instructions from the maps.)
  SmallVector<SmallPtrSet<Instruction *, 8>, 4> Keep(Groups.size());
  for (unsigned G = 0; G < Groups.size(); ++G)
    for (Instruction *I : Groups[G])
      Keep[G].insert(G == 0 ? I : cast<Instruction>(Maps[G][I]));
  for (unsigned G = 0; G < Groups.size(); ++G) {
    SmallVector<Instruction *, 8> Erase;
    for (BasicBlock *BB : Copies[G])
      for (Instruction &I : *BB)
        if ((isa<LoadInst>(I) || isa<StoreInst>(I)) && !Keep[G].contains(&I))
          Erase.push_back(&I);
    for (Instruction *I : Erase) {
      I->replaceAllUsesWith(PoisonValue::get(I->getType()));
      I->eraseFromParent();
    }
    bool Changed = true;
    while (Changed) {
      Changed = false;
      for (BasicBlock *BB : Copies[G])
        for (Instruction &I : make_early_inc_range(*BB))
          if (isInstructionTriviallyDead(&I)) {
            I.eraseFromParent();
            Changed = true;
          }
    }
  }
}

//===----------------------------------------------------------------------===//
// Fusion
//===----------------------------------------------------------------------===//

bool sameExpr(const LinearExpr &A, const LinearExpr &B) {
  if (A.Const != B.Const || A.Terms.size() != B.Terms.size())
    return false;
  for (auto &[V, C] : A.Terms)
    if (B.Terms.lookup(V) != C)
      return false;
  return true;
}

/// Section 8: a header with only the IV phi, its exit test and a branch,
/// and one body block that is the latch.
PHINode *twoBlockIV(const NaturalLoop &L, const InductionVariables &IV) {
  if (L.Blocks.size() != 2 || L.Latches[0] == L.Header)
    return nullptr;
  const InductionVariables::TripCount *TC = IV.getTripCount(L);
  if (TC->Cmp->getParent() != L.Header || L.Header->size() != 3)
    return nullptr;
  auto *Phi = dyn_cast<PHINode>(&L.Header->front());
  const Recurrence *R = Phi ? IV.getRecurrence(Phi) : nullptr;
  return R && R->IsBasic ? Phi : nullptr;
}

/// Section 5: can \p Second, right after \p First, be fused into it?
bool canFuse(Function &F, const NaturalLoop &First, const NaturalLoop &Second,
             const NaturalLoops &NL, const InductionVariables &IV) {
  PHINode *P1 = twoBlockIV(First, IV), *P2 = twoBlockIV(Second, IV);
  if (!P1 || !P2 || First.Exits[0] != Second.Preheader ||
      Second.Preheader->size() != 1 || P1->getType() != P2->getType())
    return false;

  // The same iterations.
  const Recurrence *R1 = IV.getRecurrence(P1), *R2 = IV.getRecurrence(P2);
  const auto *T1 = IV.getTripCount(First), *T2 = IV.getTripCount(Second);
  if (!sameExpr(R1->Start, R2->Start) || !sameExpr(R1->Step, R2->Step) ||
      !sameExpr(T1->Count, T2->Count) || T1->Condition != T2->Condition) {
    LLVM_DEBUG(dbgs() << "  not the same iterations\n");
    return false;
  }

  // No dependence from the second body back to the first.
  Dependences AsOne(F, NL, IV, First, Second);
  for (const Dependence &D : AsOne.dependences())
    if (Second.contains(D.Src->getParent()) &&
        First.contains(D.Sink->getParent())) {
      LLVM_DEBUG(dbgs() << "  fusion preventing: " << *D.Src << " ->" << *D.Sink
                        << '\n');
      return false;
    }
  return true;
}

/// Section 6.
void fuse(const NaturalLoop &First, const NaturalLoop &Second) {
  BasicBlock *Body1 = First.Latches[0], *Body2 = Second.Latches[0];
  auto *P1 = cast<PHINode>(&First.Header->front());
  auto *P2 = cast<PHINode>(&Second.Header->front());
  Value *Inc2 = P2->getIncomingValueForBlock(Body2);

  // The second body goes after the first, before the first's increment.
  Instruction *Where = Body1->getTerminator();
  if (auto *Inc1 = dyn_cast<Instruction>(P1->getIncomingValueForBlock(Body1)))
    if (Inc1->getParent() == Body1)
      Where = Inc1;
  P2->replaceAllUsesWith(P1);
  for (Instruction &I : make_early_inc_range(*Body2))
    if (&I != Inc2 && !I.isTerminator())
      I.moveBefore(Where->getIterator());

  BasicBlock *Preheader2 = Second.Preheader;
  First.Header->getTerminator()->replaceSuccessorWith(Preheader2,
                                                      Second.Exits[0]);
  DeleteDeadBlocks({Preheader2, Second.Header, Body2});
}

} // namespace

PreservedAnalyses LoopDistributionPass::run(Function &F,
                                            FunctionAnalysisManager &FAM) {
  const NaturalLoops &NL = FAM.getResult<NaturalLoopsAnalysis>(F);
  const InductionVariables &IV = FAM.getResult<InductionVariablesAnalysis>(F);
  const Dependences &Deps = FAM.getResult<DependencesAnalysis>(F);
  SmallVector<unsigned, 8> Children = countChildren(NL);

  // Innermost loops never share blocks, and cloning one leaves the others
  // alone, so the analyses stay right for every loop still to be done.
  bool Changed = false;
  for (const NaturalLoop &L : NL.loops()) {
    if (!hasSimpleShape(L, Children, NL, IV))
      continue;
    // Section 8: only the exit test branches.
    BasicBlock *Exiting = IV.getTripCount(L)->Cmp->getParent();
    if (llvm::any_of(L.Blocks, [&](BasicBlock *BB) {
          return BB != Exiting && !isa<UncondBrInst>(BB->getTerminator());
        }))
      continue;
    auto Groups = partition(L, Deps);
    LLVM_DEBUG(dbgs() << "distribute-loops: %" << L.Header->getName() << ": "
                      << Groups.size() << " group(s)\n");
    if (Groups.size() < 2)
      continue;
    distribute(F, L, Groups);
    Changed = true;
  }
  if (!Changed)
    return PreservedAnalyses::all();
  assert(!verifyFunction(F, &errs()) && "distribute-loops broke the IR");
  return PreservedAnalyses::none();
}

PreservedAnalyses LoopFusionPass::run(Function &F,
                                      FunctionAnalysisManager &FAM) {
  // Fuse one pair at a time and look again: the fused loop may fuse with
  // the next one.
  bool Changed = false;
  for (bool Fused = true; Fused;) {
    Fused = false;
    const NaturalLoops &NL = FAM.getResult<NaturalLoopsAnalysis>(F);
    const InductionVariables &IV = FAM.getResult<InductionVariablesAnalysis>(F);
    SmallVector<unsigned, 8> Children = countChildren(NL);
    for (const NaturalLoop &First : NL.loops()) {
      if (!hasSimpleShape(First, Children, NL, IV))
        continue;
      // The loop the exit block leads to, if any.
      BasicBlock *Next = First.Exits[0]->getSingleSuccessor();
      const NaturalLoop *Second = Next ? NL.getLoopFor(Next) : nullptr;
      if (!Second || Second == &First || Second->Parent != First.Parent ||
          !hasSimpleShape(*Second, Children, NL, IV))
        continue;
      LLVM_DEBUG(dbgs() << "fuse-loops: %" << First.Header->getName()
                        << " and %" << Second->Header->getName() << '\n');
      if (!canFuse(F, First, *Second, NL, IV))
        continue;
      fuse(First, *Second);
      Fused = Changed = true;
      FAM.invalidate(F, PreservedAnalyses::none());
      break;
    }
  }
  if (!Changed)
    return PreservedAnalyses::all();
  assert(!verifyFunction(F, &errs()) && "fuse-loops broke the IR");
  return PreservedAnalyses::none();
}

} // namespace compalgo
