//===- DataflowFramework.cpp - Gen/kill bitvector dataflow solver ---------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The worklist solver. The explanation is in
// include/CompAlgo/Dataflow/Analysis/DataflowFramework.h; the section
// numbers below refer to it. The framework has no pass of its own: its
// clients (Liveness.h, ...) are what opt runs and the tests check.
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Dataflow/Analysis/DataflowFramework.h"
#include "CompAlgo/Foundations/Analysis/DFSOrder.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Function.h"
#include <algorithm>
#include <deque>

using namespace llvm;

namespace compalgo {

DataflowResult solveDataflow(Function &F, const DataflowProblem &P) {
  const bool Forward = P.Direction == DataflowDirection::Forward;
  const bool Union = P.Meet == MeetOperator::Union;
  assert(P.Boundary.size() == P.NumFacts && "boundary has the wrong size");

  // Section 4: reverse postorder for forward problems, postorder for
  // backward ones. Unreachable blocks are not in the DFS order; they are
  // solved too (section 6), so append them.
  DFSOrder<Function *> DFS(&F);
  SmallVector<BasicBlock *, 16> Order(DFS.rpo());
  for (BasicBlock &BB : F)
    if (!DFS.isReachable(&BB))
      Order.push_back(&BB);
  if (!Forward)
    std::reverse(Order.begin(), Order.end());

  // Section 3: every set starts as the identity of the meet.
  DataflowResult R;
  const BitVector Identity(P.NumFacts, /*t=*/!Union);
  for (BasicBlock *BB : Order) {
    R.In[BB] = Identity;
    R.Out[BB] = Identity;
  }
  // Name the two sets by the direction of flow (section 1): input is where
  // facts come from, output is what the transfer function computes.
  auto &InputOf = Forward ? R.In : R.Out;
  auto &OutputOf = Forward ? R.Out : R.In;

  // A FIFO queue, plus a set so a block is never queued twice at once.
  std::deque<BasicBlock *> Worklist(Order.begin(), Order.end());
  DenseSet<BasicBlock *> OnWorklist(Order.begin(), Order.end());

  while (!Worklist.empty()) {
    BasicBlock *BB = Worklist.front();
    Worklist.pop_front();
    OnWorklist.erase(BB);

    // Meet over the neighbours on the input side, or the boundary.
    BitVector Input;
    bool IsBoundary = Forward ? BB == &F.getEntryBlock() : succ_empty(BB);
    if (IsBoundary) {
      Input = P.Boundary;
    } else {
      Input = Identity;
      auto Meet = [&](BasicBlock *Neighbour, const BasicBlock *From,
                      const BasicBlock *To) {
        // Section 5: what the neighbour sends, plus what the edge adds.
        BitVector Incoming = OutputOf[Neighbour];
        auto It = P.EdgeGen.find({From, To});
        if (It != P.EdgeGen.end())
          Incoming |= It->second;
        if (Union)
          Input |= Incoming;
        else
          Input &= Incoming;
      };
      if (Forward)
        for (BasicBlock *Pred : predecessors(BB))
          Meet(Pred, Pred, BB);
      else
        for (BasicBlock *Succ : successors(BB))
          Meet(Succ, BB, Succ);
    }
    InputOf[BB] = Input;

    // Transfer: output = Gen ∪ (input − Kill). BitVector::reset(RHS) clears
    // the bits set in RHS.
    BitVector Output = std::move(Input);
    Output.reset(P.Kill.at(BB));
    Output |= P.Gen.at(BB);
    if (Output == OutputOf[BB])
      continue; // Nothing new to tell the neighbours.
    OutputOf[BB] = std::move(Output);

    // The neighbours on the output side read this block's output.
    auto Requeue = [&](BasicBlock *N) {
      if (OnWorklist.insert(N).second)
        Worklist.push_back(N);
    };
    if (Forward)
      for (BasicBlock *Succ : successors(BB))
        Requeue(Succ);
    else
      for (BasicBlock *Pred : predecessors(BB))
        Requeue(Pred);
  }
  return R;
}

} // namespace compalgo
