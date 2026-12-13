//===- DominanceFrontierCytron.cpp - Dominance frontiers (Cytron) ---------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Pass wrappers around CytronDominanceFrontier. The algorithm itself, with
// the explanation, is in
// include/CompAlgo/Foundations/Analysis/DominanceFrontierCytron.h.
//
// CytronDominanceFrontierAnalysis computes the frontiers from our dominator
// tree (DomTreeAnalysis) and, in builds with assertions enabled, checks them
// against the definition and against llvm::DominanceFrontier.
// CytronDominanceFrontierPrinterPass prints them, run with
// `opt -passes='print<df-cytron>'`; see DominanceFrontierCommon.h for the
// format.
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Foundations/Analysis/DominanceFrontierCytron.h"
#include "DominanceFrontierCommon.h"

using namespace llvm;

namespace compalgo {

AnalysisKey CytronDominanceFrontierAnalysis::Key;

CytronDominanceFrontierAnalysis::Result
CytronDominanceFrontierAnalysis::run(Function &F,
                                     FunctionAnalysisManager &FAM) {
  auto &DT = FAM.getResult<DomTreeAnalysis>(F);
  Result DF(DT);
  verifyDominanceFrontiers(DF, DT, F);
  return DF;
}

PreservedAnalyses
CytronDominanceFrontierPrinterPass::run(Function &F,
                                        FunctionAnalysisManager &FAM) {
  // A declaration has no body, hence no CFG.
  if (F.isDeclaration())
    return PreservedAnalyses::all();

  printDominanceFrontiers(OS, F,
                          FAM.getResult<CytronDominanceFrontierAnalysis>(F),
                          FAM.getResult<DomTreeAnalysis>(F));

  // Printing changes nothing in the IR.
  return PreservedAnalyses::all();
}

} // namespace compalgo
