//===- DominatorsIterative.cpp - Dominators by iterative dataflow ---------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Pass wrappers around IterativeDominators. The algorithm itself, with the
// explanation, is in
// include/CompAlgo/Foundations/Analysis/DominatorsIterative.h.
//
// IterativeDominatorsAnalysis runs it on a function's CFG and, in builds with
// assertions enabled, checks the result against llvm::DominatorTree.
// IterativeDominatorsPrinterPass prints it, run with
// `opt -passes='print<dom-iterative>'`; see DominatorsCommon.h for the format.
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Foundations/Analysis/DominatorsIterative.h"
#include "DominatorsCommon.h"

using namespace llvm;

namespace compalgo {

AnalysisKey IterativeDominatorsAnalysis::Key;

IterativeDominatorsAnalysis::Result
IterativeDominatorsAnalysis::run(Function &F, FunctionAnalysisManager &) {
  Result Dom(&F);
  verifyAgainstLLVM(Dom, F);
  return Dom;
}

PreservedAnalyses
IterativeDominatorsPrinterPass::run(Function &F, FunctionAnalysisManager &FAM) {
  // A declaration has no body, hence no CFG.
  if (F.isDeclaration())
    return PreservedAnalyses::all();

  printDominators(OS, F, FAM.getResult<IterativeDominatorsAnalysis>(F));

  // Printing changes nothing in the IR.
  return PreservedAnalyses::all();
}

} // namespace compalgo
