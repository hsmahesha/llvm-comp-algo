//===- DominatorsCHK.cpp - Cooper-Harvey-Kennedy dominators ---------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Pass wrappers around CHKDominators. The algorithm itself, with the
// explanation, is in include/CompAlgo/Foundations/Analysis/DominatorsCHK.h.
//
// CHKDominatorsAnalysis runs it on a function's CFG and, in builds with
// assertions enabled, checks the result against llvm::DominatorTree.
// CHKDominatorsPrinterPass prints it, run with
// `opt -passes='print<dom-chk>'`; see DominatorsCommon.h for the format.
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Foundations/Analysis/DominatorsCHK.h"
#include "DominatorsCommon.h"

using namespace llvm;

namespace compalgo {

AnalysisKey CHKDominatorsAnalysis::Key;

CHKDominatorsAnalysis::Result
CHKDominatorsAnalysis::run(Function &F, FunctionAnalysisManager &) {
  Result Dom(&F);
  verifyAgainstLLVM(Dom, F);
  return Dom;
}

PreservedAnalyses CHKDominatorsPrinterPass::run(Function &F,
                                                FunctionAnalysisManager &FAM) {
  // A declaration has no body, hence no CFG.
  if (F.isDeclaration())
    return PreservedAnalyses::all();

  printDominators(OS, F, FAM.getResult<CHKDominatorsAnalysis>(F));

  // Printing changes nothing in the IR.
  return PreservedAnalyses::all();
}

} // namespace compalgo
