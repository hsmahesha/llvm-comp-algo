//===- DominanceFrontierCommon.h - Shared printing and checking -*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Code shared by the two dominance frontier analyses
// (DominanceFrontierCytron.h and DominanceFrontierCHK.h). Both print in
// exactly the same format, so one test file checks both against the same
// expected output:
//
//   Dominance frontiers for function 'diamond':
//     DF(%entry) = {}
//     DF(%then) = {%join}
//     DF(%else) = {%join}
//     DF(%join) = {}
//
// Blocks are listed in function order; each frontier is listed in reverse
// postorder, so the output does not depend on the order an algorithm found
// the blocks in.
//
// This header is private to lib/; it is not part of the algorithms.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_LIB_FOUNDATIONS_ANALYSIS_DOMINANCEFRONTIERCOMMON_H
#define COMPALGO_LIB_FOUNDATIONS_ANALYSIS_DOMINANCEFRONTIERCOMMON_H

#include "CompAlgo/Foundations/Analysis/DomTree.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/Analysis/DominanceFrontier.h"
#include "llvm/IR/BasicBlock.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/Function.h"
#include "llvm/Support/raw_ostream.h"

#include <cassert>

namespace compalgo {

template <typename DFT>
void printDominanceFrontiers(llvm::raw_ostream &OS, llvm::Function &F,
                             const DFT &DF,
                             const DomTree<llvm::BasicBlock *> &DT) {
  OS << "Dominance frontiers for function '" << F.getName() << "':\n";
  for (llvm::BasicBlock &X : F) {
    OS << "  DF(";
    X.printAsOperand(OS, /*PrintType=*/false);
    if (!DT.contains(&X)) {
      OS << "): unreachable\n";
      continue;
    }
    OS << ") = {";
    bool First = true;
    for (llvm::BasicBlock *Y : DT.nodesInRPO()) {
      if (!llvm::is_contained(DF.frontier(&X), Y))
        continue;
      if (!First)
        OS << ' ';
      First = false;
      Y->printAsOperand(OS, /*PrintType=*/false);
    }
    OS << "}\n";
  }
}

/// Self-checks, run on every test in builds with assertions enabled, so a
/// bug shows up as an assertion failure even if a test's expected output
/// was written wrongly.
template <typename DFT>
void verifyDominanceFrontiers(const DFT &DF,
                              const DomTree<llvm::BasicBlock *> &DT,
                              llvm::Function &F) {
#ifndef NDEBUG
  // 1. The definition itself (DominanceFrontierCytron.h, section 3): Y is
  //    in DF(X) iff X dominates a predecessor of Y and does not strictly
  //    dominate Y.
  for (llvm::BasicBlock *X : DT.nodesInRPO()) {
    for (llvm::BasicBlock *Y : DT.nodesInRPO()) {
      bool DominatesAPred =
          llvm::any_of(llvm::predecessors(Y),
                       [&](llvm::BasicBlock *P) { return DT.dominates(X, P); });
      bool Expected = DominatesAPred && !DT.properlyDominates(X, Y);
      assert(llvm::is_contained(DF.frontier(X), Y) == Expected &&
             "frontier disagrees with the definition");
    }
  }

  // 2. LLVM's own llvm::DominanceFrontier: same sets.
  llvm::DominatorTree LLVMDT(F);
  llvm::DominanceFrontier LLVMDF;
  LLVMDF.analyze(LLVMDT);
  for (llvm::BasicBlock *X : DT.nodesInRPO()) {
    auto It = LLVMDF.find(X);
    unsigned LLVMSize = It == LLVMDF.end() ? 0 : It->second.size();
    assert(DF.frontier(X).size() == LLVMSize &&
           "frontier size disagrees with llvm::DominanceFrontier");
    for (llvm::BasicBlock *Y : DF.frontier(X))
      assert(It->second.contains(Y) &&
             "frontier disagrees with llvm::DominanceFrontier");
  }
#endif
}

} // namespace compalgo

#endif // COMPALGO_LIB_FOUNDATIONS_ANALYSIS_DOMINANCEFRONTIERCOMMON_H
