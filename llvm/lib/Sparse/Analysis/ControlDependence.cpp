//===- ControlDependence.cpp - Control dependence -------------------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Control dependence as the reverse dominance frontier. The explanation,
// with a worked example, is in
// include/CompAlgo/Sparse/Analysis/ControlDependence.h; the section numbers
// below refer to it.
//
// ControlDependencePrinterPass prints, for each block in function order, the
// blocks it is control dependent on; this is what the lit tests check:
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes='print<control-dependence>' \
//         -disable-output test.ll
//   Control dependence for function 'worked_example':
//     %entry: none
//     %then: %entry
//     %inner: %then
//     ...
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Sparse/Analysis/ControlDependence.h"
#include "CompAlgo/Essentials/Analysis/PostDominators.h"
#include "CompAlgo/Foundations/Analysis/DominanceFrontierCytron.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Function.h"
#include "llvm/Support/raw_ostream.h"

using namespace llvm;

namespace compalgo {

ControlDependence::ControlDependence(Function &F, const PostDomTree &PDT) {
  // Section 3: the dominance frontier of the reverse CFG, from layer 0's
  // code, unchanged. Its nodes are reverse-CFG nodes; ->Block gives the
  // basic block.
  CytronDominanceFrontier<ReverseCFG *> RDF(PDT.tree());
  const ReverseCFG &RCFG = PDT.reverseCFG();

  // Number the blocks, so the lists can be sorted into function order (the
  // frontier comes in no particular order).
  DenseMap<const BasicBlock *, unsigned> Position;
  unsigned Next = 0;
  for (BasicBlock &BB : F)
    Position[&BB] = Next++;

  for (BasicBlock &BB : F) {
    if (!PDT.reachesExit(&BB)) {
      NoExit.insert(&BB); // Section 7: no post-dominators, no answer.
      continue;
    }
    SmallVector<BasicBlock *, 2> &List = Controllers[&BB];
    for (ReverseCFG::Node *X : RDF.frontier(RCFG.getNode(&BB)))
      List.push_back(X->Block);
    sort(List, [&](BasicBlock *A, BasicBlock *B) {
      return Position[A] < Position[B];
    });
  }
}

ArrayRef<BasicBlock *>
ControlDependence::controllers(const BasicBlock *BB) const {
  auto It = Controllers.find(BB);
  if (It == Controllers.end())
    return {};
  return It->second;
}

AnalysisKey ControlDependenceAnalysis::Key;

#ifndef NDEBUG
/// Self-check, run on every test in builds with assertions enabled, so a bug
/// shows up as an assertion failure even if a test's expected output was
/// written wrongly.
///
/// Recomputes control dependence by the edge walk of Ferrante et al.
/// (section 4) and compares the two answers, block by block.
static void verify(const ControlDependence &Ours, const PostDomTree &PDT,
                   Function &F) {
  DenseMap<const BasicBlock *, DenseSet<const BasicBlock *>> Walk;
  for (BasicBlock &X : F) {
    if (!PDT.reachesExit(&X))
      continue;
    BasicBlock *Stop = PDT.getIPDom(&X); // Null: the virtual exit.
    for (BasicBlock *S : successors(&X)) {
      // An edge into code that never exits counts for nothing (section 7);
      // an edge to a strict post-dominator of X decides nothing. (Not
      // "post-dominator": a self-loop X -> X does decide, section 4.)
      if (!PDT.reachesExit(S) || (S != &X && PDT.postDominates(S, &X)))
        continue;
      for (BasicBlock *Y = S; Y != Stop; Y = PDT.getIPDom(Y))
        Walk[Y].insert(&X);
    }
  }

  for (BasicBlock &BB : F) {
    ArrayRef<BasicBlock *> List = Ours.controllers(&BB);
    const DenseSet<const BasicBlock *> &Expected = Walk[&BB];
    assert(List.size() == Expected.size() &&
           "control dependence differs from the edge walk");
    for (BasicBlock *X : List)
      assert(Expected.contains(X) &&
             "control dependence differs from the edge walk");
  }
}
#endif

ControlDependence ControlDependenceAnalysis::run(Function &F,
                                                 FunctionAnalysisManager &FAM) {
  auto &PDT = FAM.getResult<PostDominatorsAnalysis>(F);
  ControlDependence CD(F, PDT);
#ifndef NDEBUG
  verify(CD, PDT, F);
#endif
  return CD;
}

PreservedAnalyses
ControlDependencePrinterPass::run(Function &F, FunctionAnalysisManager &FAM) {
  // A declaration has no body, hence no CFG.
  if (F.isDeclaration())
    return PreservedAnalyses::all();

  auto &CD = FAM.getResult<ControlDependenceAnalysis>(F);
  OS << "Control dependence for function '" << F.getName() << "':\n";
  for (BasicBlock &BB : F) {
    OS << "  ";
    BB.printAsOperand(OS, /*PrintType=*/false);
    OS << ':';
    if (!CD.reachesExit(&BB)) {
      OS << " never reaches an exit\n";
      continue;
    }
    if (CD.controllers(&BB).empty())
      OS << " none";
    for (BasicBlock *X : CD.controllers(&BB)) {
      OS << ' ';
      X->printAsOperand(OS, /*PrintType=*/false);
    }
    OS << '\n';
  }

  // Printing changes nothing in the IR.
  return PreservedAnalyses::all();
}

} // namespace compalgo
