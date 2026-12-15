//===- Unrolling.cpp - Loop unrolling -------------------------------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Loop unrolling by copying header and body, keeping the exit tests that
// can be true. The explanation is in
// include/CompAlgo/Dependence/Transforms/Unrolling.h; the section numbers
// below refer to it.
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes=unroll-loops -S test.ll
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Dependence/Transforms/Unrolling.h"
#include "CompAlgo/Essentials/Analysis/NaturalLoops.h"
#include "CompAlgo/Loops/Analysis/InductionVariables.h"
#include "llvm/Analysis/ConstantFolding.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Transforms/Utils/BasicBlockUtils.h"
#include "llvm/Transforms/Utils/Cloning.h"
#include "llvm/Transforms/Utils/Local.h"
#include "llvm/Transforms/Utils/ValueMapper.h"

using namespace llvm;

namespace compalgo {

namespace {

constexpr unsigned UnrollFactor = 4;
constexpr int64_t FullUnrollMaxCount = 8;

/// Section 4: a header holding the phis and the exit test, and one body
/// block that is the latch; nothing used after the loop.
bool hasTwoBlockShape(const NaturalLoop &L, const InductionVariables &IV) {
  if (L.Blocks.size() != 2 || !L.Preheader || L.Latches.size() != 1 ||
      L.Latches[0] == L.Header || L.Exits.size() != 1)
    return false;
  const InductionVariables::TripCount *TC = IV.getTripCount(L);
  if (!TC || TC->Cmp->getParent() != L.Header ||
      !isa<CondBrInst>(L.Header->getTerminator()))
    return false;
  for (BasicBlock *BB : L.Blocks)
    for (Instruction &I : *BB)
      for (User *U : I.users())
        if (!L.contains(cast<Instruction>(U)->getParent()))
          return false;
  return true;
}

/// Sections 2 and 3: unroll \p L into \p U copies. \p Count is the known
/// backedge-taken count, if any.
void unroll(const NaturalLoop &L, unsigned U, std::optional<int64_t> Count) {
  BasicBlock *Header = L.Header, *Body = L.Latches[0], *Exit = L.Exits[0];

  // Copy 1 is the loop itself. Copy k's phis become the values copy k - 1
  // computed for the next iteration.
  SmallVector<BasicBlock *, 8> Headers = {Header}, Bodies = {Body};
  std::vector<ValueToValueMapTy> Maps(U); // Maps[k - 1]: copy 1 to copy k.
  auto ValueIn = [&](unsigned K, Value *V) -> Value * {
    if (K == 1)
      return V;
    Value *Mapped = Maps[K - 1].lookup(V);
    return Mapped ? Mapped : V; // Invariants are not copied.
  };
  for (unsigned K = 2; K <= U; ++K) {
    ValueToValueMapTy &VM = Maps[K - 1];
    std::string Suffix = "." + std::to_string(K);
    BasicBlock *H = CloneBasicBlock(Header, VM, Suffix, Header->getParent());
    BasicBlock *B = CloneBasicBlock(Body, VM, Suffix, Header->getParent());
    H->moveAfter(Bodies.back());
    B->moveAfter(H);
    VM[Header] = H;
    VM[Body] = B;
    for (PHINode &Phi : Header->phis()) {
      auto *Copy = cast<PHINode>(VM[&Phi]);
      VM[&Phi] = ValueIn(K - 1, Phi.getIncomingValueForBlock(Body));
      Copy->eraseFromParent();
    }
    remapInstructionsInBlocks({H, B}, VM);
    Headers.push_back(H);
    Bodies.push_back(B);
  }

  // Chain the copies: body k goes to header k + 1, the last back to the
  // first, whose phis now take the last copy's values.
  for (unsigned K = 1; K <= U; ++K)
    Bodies[K - 1]->getTerminator()->setSuccessor(0, Headers[K % U]);
  for (PHINode &Phi : Header->phis()) {
    Value *Next = Phi.getIncomingValueForBlock(Body);
    Phi.setIncomingValueForBlock(Body, ValueIn(U, Next));
    Phi.setIncomingBlock(Phi.getBasicBlockIndex(Body), Bodies.back());
  }

  // Section 3: with C known, header k (visit k - 1, U + k - 1, ...) leaves
  // only on visit C. Tests whose answer is known become plain branches.
  if (Count) {
    for (unsigned K = 1; K <= U; ++K) {
      int64_t Visit = K - 1;
      bool Partial = *Count % U == 0 && K > 1; // Never leaves.
      bool Full = *Count + 1 == int64_t(U);    // Leaves iff Visit == C.
      if (!Partial && !Full)
        continue;
      BasicBlock *H = Headers[K - 1];
      Instruction *Term = H->getTerminator();
      BasicBlock *Target = Full && Visit == *Count ? Exit : Bodies[K - 1];
      UncondBrInst::Create(Target, Term->getIterator());
      if (Target == Exit)
        Bodies[K - 1]->removePredecessor(H);
      else
        Exit->removePredecessor(H);
      Instruction *Cond = dyn_cast<Instruction>(Term->getOperand(0));
      Term->eraseFromParent();
      if (Cond && isInstructionTriviallyDead(Cond))
        Cond->eraseFromParent();
    }
    if (*Count + 1 == int64_t(U)) {
      // Full: the last body is unreachable; with it goes the back edge.
      DeleteDeadBlocks({Bodies.back()});
      Bodies.pop_back();
      FoldSingleEntryPHINodes(Header);
    }
  }

  // Straight chains of blocks become one block; constants fold.
  SmallVector<BasicBlock *, 16> All;
  for (unsigned K = 0; K < Headers.size(); ++K) {
    All.push_back(Headers[K]);
    if (K < Bodies.size())
      All.push_back(Bodies[K]);
  }
  for (BasicBlock *BB : All) {
    BasicBlock *Pred = BB->getSinglePredecessor();
    if (Pred && Pred->getSingleSuccessor() == BB &&
        MergeBlockIntoPredecessor(BB))
      BB = Pred;
    const DataLayout &DL = BB->getDataLayout();
    for (Instruction &I : make_early_inc_range(*BB))
      if (Constant *C = ConstantFoldInstruction(&I, DL)) {
        I.replaceAllUsesWith(C);
        I.eraseFromParent();
      }
  }
}

} // namespace

PreservedAnalyses LoopUnrollingPass::run(Function &F,
                                         FunctionAnalysisManager &FAM) {
  const NaturalLoops &NL = FAM.getResult<NaturalLoopsAnalysis>(F);
  const InductionVariables &IV = FAM.getResult<InductionVariablesAnalysis>(F);

  SmallVector<unsigned, 8> Children(NL.loops().size(), 0);
  for (const NaturalLoop &L : NL.loops())
    if (L.Parent >= 0)
      ++Children[L.Parent];

  // Innermost loops share no blocks, and unrolling one leaves the others
  // alone.
  bool Changed = false;
  for (const NaturalLoop &L : NL.loops()) {
    if (Children[&L - NL.loops().begin()] != 0 || !hasTwoBlockShape(L, IV))
      continue;
    const InductionVariables::TripCount *TC = IV.getTripCount(L);
    std::optional<int64_t> Count;
    if (TC->Condition.empty() && TC->Count.isConstant())
      Count = TC->Count.Const;
    if (Count && *Count <= FullUnrollMaxCount)
      unroll(L, *Count + 1, Count);
    else
      unroll(L, UnrollFactor, Count);
    Changed = true;
  }
  if (!Changed)
    return PreservedAnalyses::all();
  assert(!verifyFunction(F, &errs()) && "unroll-loops broke the IR");
  return PreservedAnalyses::none();
}

} // namespace compalgo
