//===- EdgeClassification.cpp - DFS edge classification -------------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Pass wrappers around the EdgeClassification algorithm. The algorithm
// itself, with the explanation of how it works, is in
// include/CompAlgo/Foundations/Analysis/EdgeClassification.h.
//
// EdgeClassificationAnalysis runs it on a function's CFG.
// EdgeClassificationPrinterPass prints every edge with its kind, in the order
// DFS looked at them, which is what the lit tests check:
//
//   $ opt -load-pass-plugin=CompAlgo.so \
//         -passes='print<edge-classification>' -disable-output test.ll
//   Edge classification for function 'loop':
//     %entry -> %header: tree
//     %header -> %body: tree
//     %body -> %header: back
//     %header -> %exit: tree
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Foundations/Analysis/EdgeClassification.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/Analysis/CFG.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Function.h"
#include "llvm/Support/raw_ostream.h"

using namespace llvm;

namespace compalgo {

StringRef getEdgeKindName(EdgeKind Kind) {
  switch (Kind) {
  case EdgeKind::Tree:
    return "tree";
  case EdgeKind::Back:
    return "back";
  case EdgeKind::Forward:
    return "forward";
  case EdgeKind::Cross:
    return "cross";
  }
  llvm_unreachable("all edge kinds are handled above");
}

AnalysisKey EdgeClassificationAnalysis::Key;

#ifndef NDEBUG
/// Self-checks, run on every test in builds with assertions enabled, so a
/// bug shows up as an assertion failure even if a test's expected output was
/// written wrongly.
static void verify(const EdgeClassificationAnalysis::Result &EC,
                   const Function &F) {
  using BlockPair = std::pair<const BasicBlock *, const BasicBlock *>;

  // 1. LLVM's FindFunctionBackedges() runs the same DFS and reports an edge
  //    as a back edge when its target is still on the DFS stack, so it must
  //    find exactly our back edges, in the same order.
  SmallVector<BlockPair> LLVMBackEdges;
  FindFunctionBackedges(F, LLVMBackEdges);
  SmallVector<BlockPair> OurBackEdges;
  for (const auto &E : EC.edges())
    if (E.Kind == EdgeKind::Back)
      OurBackEdges.emplace_back(E.From, E.To);
  assert(OurBackEdges == LLVMBackEdges &&
         "back edges disagree with llvm::FindFunctionBackedges");

  // 2. The tree edges form a tree over all blocks DFS reached, and a tree
  //    with N nodes has N - 1 edges.
  DenseSet<const BasicBlock *> Reached = {&F.getEntryBlock()};
  unsigned NumTreeEdges = 0;
  for (const auto &E : EC.edges()) {
    Reached.insert(E.To);
    if (E.Kind == EdgeKind::Tree)
      ++NumTreeEdges;
  }
  assert(NumTreeEdges == Reached.size() - 1 &&
         "tree edges do not form a tree over the reachable blocks");
}
#endif

EdgeClassificationAnalysis::Result
EdgeClassificationAnalysis::run(Function &F, FunctionAnalysisManager &) {
  Result EC(&F);
#ifndef NDEBUG
  verify(EC, F);
#endif
  return EC;
}

PreservedAnalyses
EdgeClassificationPrinterPass::run(Function &F, FunctionAnalysisManager &FAM) {
  // A declaration has no body, hence no CFG to walk.
  if (F.isDeclaration())
    return PreservedAnalyses::all();

  auto &EC = FAM.getResult<EdgeClassificationAnalysis>(F);
  OS << "Edge classification for function '" << F.getName() << "':\n";
  for (const auto &E : EC.edges()) {
    OS << "  ";
    E.From->printAsOperand(OS, /*PrintType=*/false);
    OS << " -> ";
    E.To->printAsOperand(OS, /*PrintType=*/false);
    OS << ": " << getEdgeKindName(E.Kind) << '\n';
  }

  // Printing changes nothing in the IR.
  return PreservedAnalyses::all();
}

} // namespace compalgo
