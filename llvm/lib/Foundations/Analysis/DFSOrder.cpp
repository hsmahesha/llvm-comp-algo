//===- DFSOrder.cpp - Depth-first search orderings ------------------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Pass wrappers around the DFSOrder algorithm. The algorithm itself, with the
// explanation of how it works, is in
// include/CompAlgo/Foundations/Analysis/DFSOrder.h.
//
// DFSOrderAnalysis runs DFSOrder on a function's CFG. DFSOrderPrinterPass
// prints the result, which is what the lit tests check:
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes='print<dfs-order>' \
//         -disable-output test.ll
//   DFS orderings for function 'diamond':
//     preorder: %entry %then %join %else
//     postorder: %join %then %else %entry
//     rpo: %entry %else %then %join
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Foundations/Analysis/DFSOrder.h"

#include "llvm/ADT/PostOrderIterator.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Function.h"
#include "llvm/Support/raw_ostream.h"

using namespace llvm;

namespace compalgo {

AnalysisKey DFSOrderAnalysis::Key;

DFSOrderAnalysis::Result DFSOrderAnalysis::run(Function &F,
                                               FunctionAnalysisManager &) {
  Result DFS(&F);

  // Self-check: LLVM's own post_order() must produce the same postorder.
  // This runs on every test in builds with assertions enabled, so a bug in
  // our DFS shows up as an assertion failure even if a test's expected
  // output was written wrongly.
  assert(equal(DFS.postorder(), post_order(&F)) &&
         "DFSOrder disagrees with llvm::post_order");
  return DFS;
}

/// Print "  <Label>: %bb1 %bb2 ..." on one line. Unnamed blocks print by
/// their number, e.g. %0.
template <typename RangeT>
static void printBlocks(raw_ostream &OS, StringRef Label, RangeT &&Blocks) {
  OS << "  " << Label << ":";
  for (const BasicBlock *BB : Blocks) {
    OS << ' ';
    BB->printAsOperand(OS, /*PrintType=*/false);
  }
  OS << '\n';
}

PreservedAnalyses DFSOrderPrinterPass::run(Function &F,
                                           FunctionAnalysisManager &FAM) {
  // A declaration has no body, hence no CFG to walk.
  if (F.isDeclaration())
    return PreservedAnalyses::all();

  auto &DFS = FAM.getResult<DFSOrderAnalysis>(F);
  OS << "DFS orderings for function '" << F.getName() << "':\n";
  printBlocks(OS, "preorder", DFS.preorder());
  printBlocks(OS, "postorder", DFS.postorder());
  printBlocks(OS, "rpo", DFS.rpo());

  // Blocks DFS never reached are in no ordering; list them so the output
  // accounts for every block in the function.
  SmallVector<BasicBlock *> Unreachable;
  for (BasicBlock &BB : F)
    if (!DFS.isReachable(&BB))
      Unreachable.push_back(&BB);
  if (!Unreachable.empty())
    printBlocks(OS, "unreachable", Unreachable);

  // Printing changes nothing in the IR.
  return PreservedAnalyses::all();
}

} // namespace compalgo
