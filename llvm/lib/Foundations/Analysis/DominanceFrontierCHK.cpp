//===- DominanceFrontierCHK.cpp - Dominance frontiers (CHK) ---------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Pass wrappers around CHKDominanceFrontier. The algorithm itself, with
// the explanation, is in
// include/CompAlgo/Foundations/Analysis/DominanceFrontierCHK.h.
//
// CHKDominanceFrontierAnalysis computes the frontiers from our dominator
// tree (DomTreeAnalysis) and, in builds with assertions enabled, checks them
// against the definition and against llvm::DominanceFrontier.
// CHKDominanceFrontierPrinterPass prints them, run with
// `opt -passes='print<df-chk>'`; see DominanceFrontierCommon.h for the
// format.
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Foundations/Analysis/DominanceFrontierCHK.h"
#include "DominanceFrontierCommon.h"

using namespace llvm;

namespace compalgo {

AnalysisKey CHKDominanceFrontierAnalysis::Key;

CHKDominanceFrontierAnalysis::Result
CHKDominanceFrontierAnalysis::run(Function &F, FunctionAnalysisManager &FAM) {
  auto &DT = FAM.getResult<DomTreeAnalysis>(F);
  Result DF(DT);
  verifyDominanceFrontiers(DF, DT, F);
  return DF;
}

PreservedAnalyses
CHKDominanceFrontierPrinterPass::run(Function &F,
                                     FunctionAnalysisManager &FAM) {
  // A declaration has no body, hence no CFG.
  if (F.isDeclaration())
    return PreservedAnalyses::all();

  printDominanceFrontiers(OS, F, FAM.getResult<CHKDominanceFrontierAnalysis>(F),
                          FAM.getResult<DomTreeAnalysis>(F));

  // Printing changes nothing in the IR.
  return PreservedAnalyses::all();
}

} // namespace compalgo
