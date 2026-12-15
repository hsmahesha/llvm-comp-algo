//===- NaturalLoops.cpp - Natural loops and the loop nest -----------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Finds natural loops. The explanation, with a worked example, is in
// include/CompAlgo/Essentials/Analysis/NaturalLoops.h; the section numbers
// below refer to it.
//
// NaturalLoopsPrinterPass prints every loop, outer loops first, then any
// irreducible edge; this is what the lit tests check:
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes='print<natural-loops>' \
//         -disable-output test.ll
//   Natural loops for function 'worked_example':
//     loop %outer: depth 1
//       latches: %latch
//       blocks: %outer %inner %latch
//       exits: %exit
//       preheader: %entry
//     loop %inner: depth 2, inside loop %outer
//       ...
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Essentials/Analysis/NaturalLoops.h"
#include "CompAlgo/Foundations/Analysis/DomTree.h"
#include "CompAlgo/Foundations/Analysis/EdgeClassification.h"

#include "llvm/ADT/PostOrderIterator.h"
#include "llvm/Analysis/CFG.h"
#include "llvm/Analysis/LoopInfo.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/Function.h"
#include "llvm/Support/raw_ostream.h"

using namespace llvm;

namespace compalgo {

/// Section 3, step 2: the body of the loop with header \p Header and
/// latches \p Latches, by a backward walk from the latches.
static SmallPtrSet<const BasicBlock *, 8>
findBody(BasicBlock *Header, ArrayRef<BasicBlock *> Latches,
         const DomTree<BasicBlock *> &DT) {
  // The header goes in first, so the walk stops there and never reaches
  // the code before the loop.
  SmallPtrSet<const BasicBlock *, 8> Body;
  Body.insert(Header);
  SmallVector<BasicBlock *, 8> Worklist(Latches.begin(), Latches.end());
  while (!Worklist.empty()) {
    BasicBlock *BB = Worklist.pop_back_val();
    if (!Body.insert(BB).second)
      continue; // Already in the loop.
    for (BasicBlock *Pred : predecessors(BB))
      if (DT.contains(Pred)) // Unreachable blocks are in no loop.
        Worklist.push_back(Pred);
  }
  return Body;
}

/// Section 3, step 4: the preheader, or null. It is the only block outside
/// the loop that jumps to the header, and the header must be its only
/// successor. (All predecessors count here, even unreachable ones, as in
/// LLVM: an unreachable block jumping to the header still enters the loop.)
static BasicBlock *findPreheader(const NaturalLoop &L) {
  BasicBlock *Outside = nullptr;
  for (BasicBlock *Pred : predecessors(L.Header)) {
    if (L.contains(Pred))
      continue;
    if (Outside && Outside != Pred)
      return nullptr; // Entered from two different blocks.
    Outside = Pred;
  }
  if (!Outside || Outside->getTerminator()->getNumSuccessors() != 1)
    return nullptr;
  return Outside;
}

NaturalLoops::NaturalLoops(ArrayRef<Edge> RetreatingEdges,
                           const DomTree<BasicBlock *> &DT) {
  // Step 1: keep the retreating edges whose target dominates their source;
  // group their sources (the latches) by header. The others are irreducible.
  DenseMap<BasicBlock *, SmallVector<BasicBlock *, 2>> LatchesOf;
  for (const Edge &E : RetreatingEdges) {
    if (DT.dominates(E.To, E.From))
      LatchesOf[E.To].push_back(E.From);
    else
      IrreducibleEdges.push_back(E);
  }

  // Steps 2 and 3, one header at a time in reverse postorder, so a loop's
  // parent is always built before it.
  for (BasicBlock *Header : DT.nodesInRPO()) {
    auto It = LatchesOf.find(Header);
    if (It == LatchesOf.end())
      continue; // Not a header.

    NaturalLoop L;
    L.Header = Header;
    L.Latches = It->second;
    L.BlockSet = findBody(Header, L.Latches, DT);

    // List the blocks and exits in RPO, so the output does not depend on
    // the order of the walk.
    SmallPtrSet<const BasicBlock *, 4> ExitSet;
    for (const BasicBlock *BB : L.BlockSet)
      for (const BasicBlock *Succ : successors(BB))
        if (!L.contains(Succ))
          ExitSet.insert(Succ);
    for (BasicBlock *BB : DT.nodesInRPO()) {
      if (L.contains(BB))
        L.Blocks.push_back(BB);
      else if (ExitSet.contains(BB))
        L.Exits.push_back(BB);
    }

    // Step 3: the parent is the innermost loop seen so far that contains
    // the header. Loops seen so far are outer loops or unrelated ones, and
    // the loops containing the header are nested in each other, so the
    // last one found is the innermost.
    for (int I = Loops.size() - 1; I >= 0; --I)
      if (Loops[I].contains(Header)) {
        L.Parent = I;
        L.Depth = Loops[I].Depth + 1;
        break;
      }

    L.Preheader = findPreheader(L);
    Loops.push_back(std::move(L));
  }

  // The innermost loop of each block: loops come outer first, so a later
  // loop containing the block is deeper and overwrites the entry.
  for (unsigned I = 0, E = Loops.size(); I != E; ++I)
    for (const BasicBlock *BB : Loops[I].Blocks)
      InnermostLoop[BB] = I;
}

const NaturalLoop *NaturalLoops::getLoopFor(const BasicBlock *BB) const {
  auto It = InnermostLoop.find(BB);
  return It == InnermostLoop.end() ? nullptr : &Loops[It->second];
}

AnalysisKey NaturalLoopsAnalysis::Key;

#ifndef NDEBUG
/// Self-check, run on every test in builds with assertions enabled, so a bug
/// shows up as an assertion failure even if a test's expected output was
/// written wrongly.
///
/// llvm::LoopInfo is LLVM's loop nest: it must find the same loops, with the
/// same blocks, latches, exits, preheader and parent. And
/// llvm::containsIrreducibleCFG must agree on reducibility.
static void verify(const NaturalLoops &Ours, Function &F) {
  DominatorTree LLVMDT(F);
  LoopInfo LI(LLVMDT);

  SmallVector<Loop *, 8> LLVMLoops = LI.getLoopsInPreorder();
  assert(LLVMLoops.size() == Ours.loops().size() &&
         "different number of loops than llvm::LoopInfo");
  for (Loop *LLVMLoop : LLVMLoops) {
    const NaturalLoop *L = Ours.getLoopFor(LLVMLoop->getHeader());
    assert(L && L->Header == LLVMLoop->getHeader() &&
           "llvm::LoopInfo has a loop with a header we missed");
    assert(L->Depth == LLVMLoop->getLoopDepth() && "depth differs");
    assert(L->Blocks.size() == LLVMLoop->getNumBlocks() &&
           all_of(L->Blocks,
                  [&](BasicBlock *BB) { return LLVMLoop->contains(BB); }) &&
           "loop blocks differ");
    SmallVector<BasicBlock *, 4> LLVMLatches;
    LLVMLoop->getLoopLatches(LLVMLatches);
    assert(
        LLVMLatches.size() == L->Latches.size() &&
        all_of(LLVMLatches,
               [&](BasicBlock *BB) { return is_contained(L->Latches, BB); }) &&
        "latches differ");
    SmallVector<BasicBlock *, 4> LLVMExits;
    LLVMLoop->getUniqueExitBlocks(LLVMExits);
    assert(LLVMExits.size() == L->Exits.size() &&
           all_of(LLVMExits,
                  [&](BasicBlock *BB) { return is_contained(L->Exits, BB); }) &&
           "exits differ");
    assert(L->Preheader == LLVMLoop->getLoopPreheader() && "preheader differs");
    Loop *LLVMParent = LLVMLoop->getParentLoop();
    assert((L->Parent < 0) == !LLVMParent &&
           (!LLVMParent ||
            Ours.loops()[L->Parent].Header == LLVMParent->getHeader()) &&
           "parent differs");
  }

  ReversePostOrderTraversal<const Function *> RPOT(&F);
  assert(containsIrreducibleCFG<const BasicBlock *>(RPOT, LI) ==
             !Ours.irreducibleEdges().empty() &&
         "reducibility differs from llvm::containsIrreducibleCFG");
}
#endif

NaturalLoopsAnalysis::Result
NaturalLoopsAnalysis::run(Function &F, FunctionAnalysisManager &FAM) {
  // Built on two layer 0 analyses: the DFS back (retreating) edges and the
  // dominator tree.
  auto &Classification = FAM.getResult<EdgeClassificationAnalysis>(F);
  auto &DT = FAM.getResult<DomTreeAnalysis>(F);

  SmallVector<NaturalLoops::Edge, 8> RetreatingEdges;
  for (const auto &E : Classification.edges())
    if (E.Kind == EdgeKind::Back)
      RetreatingEdges.push_back({E.From, E.To});

  NaturalLoops Loops(RetreatingEdges, DT);
#ifndef NDEBUG
  verify(Loops, F);
#endif
  return Loops;
}

/// Prints a list of blocks as ` %a %b`, or ` none` if it is empty.
static void printBlocks(raw_ostream &OS, ArrayRef<BasicBlock *> Blocks) {
  if (Blocks.empty())
    OS << " none";
  for (BasicBlock *BB : Blocks) {
    OS << ' ';
    BB->printAsOperand(OS, /*PrintType=*/false);
  }
}

PreservedAnalyses NaturalLoopsPrinterPass::run(Function &F,
                                               FunctionAnalysisManager &FAM) {
  // A declaration has no body, hence no CFG.
  if (F.isDeclaration())
    return PreservedAnalyses::all();

  auto &Loops = FAM.getResult<NaturalLoopsAnalysis>(F);
  OS << "Natural loops for function '" << F.getName() << "':\n";
  if (Loops.loops().empty())
    OS << "  no loops\n";
  for (const NaturalLoop &L : Loops.loops()) {
    OS << "  loop ";
    L.Header->printAsOperand(OS, /*PrintType=*/false);
    OS << ": depth " << L.Depth;
    if (L.Parent >= 0) {
      OS << ", inside loop ";
      Loops.loops()[L.Parent].Header->printAsOperand(OS, /*PrintType=*/false);
    }
    OS << "\n    latches:";
    printBlocks(OS, L.Latches);
    OS << "\n    blocks:";
    printBlocks(OS, L.Blocks);
    OS << "\n    exits:";
    printBlocks(OS, L.Exits);
    OS << "\n    preheader:";
    printBlocks(OS,
                L.Preheader ? ArrayRef(L.Preheader) : ArrayRef<BasicBlock *>());
    OS << '\n';
  }
  for (const NaturalLoops::Edge &E : Loops.irreducibleEdges()) {
    OS << "  irreducible: ";
    E.From->printAsOperand(OS, /*PrintType=*/false);
    OS << " -> ";
    E.To->printAsOperand(OS, /*PrintType=*/false);
    OS << " closes a cycle, but ";
    E.To->printAsOperand(OS, /*PrintType=*/false);
    OS << " does not dominate ";
    E.From->printAsOperand(OS, /*PrintType=*/false);
    OS << '\n';
  }

  // Printing changes nothing in the IR.
  return PreservedAnalyses::all();
}

} // namespace compalgo
