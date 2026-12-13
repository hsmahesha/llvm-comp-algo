//===- SCC.cpp - Strongly connected components (Tarjan) -------------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Pass wrappers around Tarjan's SCC algorithm. The algorithm itself, with the
// step-by-step explanation, is in include/CompAlgo/Foundations/Analysis/SCC.h.
//
// SCCAnalysis runs it on a function's CFG. SCCPrinterPass prints the SCCs,
// sinks first, marking those that contain a cycle; this is what the lit
// tests check:
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes='print<scc>' \
//         -disable-output test.ll
//   SCCs for function 'while_loop' (sinks first):
//     SCC 0: %exit
//     SCC 1: %header %body (cycle)
//     SCC 2: %entry
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Foundations/Analysis/SCC.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SCCIterator.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Function.h"
#include "llvm/Support/raw_ostream.h"

using namespace llvm;

namespace compalgo {

AnalysisKey SCCAnalysis::Key;

#ifndef NDEBUG
/// Self-check, run on every test in builds with assertions enabled, so a bug
/// shows up as an assertion failure even if a test's expected output was
/// written wrongly.
///
/// llvm::scc_iterator is LLVM's own Tarjan implementation, with the same DFS
/// order, so it must produce the same SCCs in the same order. (It may list
/// the nodes inside an SCC in a different order, so compare them as sets.)
static void verify(const SCCAnalysis::Result &Info, Function &F) {
  unsigned Index = 0;
  for (auto It = scc_begin(&F); !It.isAtEnd(); ++It, ++Index) {
    const std::vector<BasicBlock *> &LLVMComponent = *It;
    assert(Index < Info.sccs().size() && "fewer SCCs than llvm::scc_iterator");
    ArrayRef<BasicBlock *> Ours = Info.sccs()[Index];
    DenseSet<BasicBlock *> OurNodes(Ours.begin(), Ours.end());
    assert(Ours.size() == LLVMComponent.size() &&
           all_of(LLVMComponent,
                  [&](BasicBlock *BB) { return OurNodes.contains(BB); }) &&
           "SCC disagrees with llvm::scc_iterator");
    assert(SCCAnalysis::Result::hasCycle(Ours) == It.hasCycle() &&
           "hasCycle disagrees with llvm::scc_iterator");
  }
  assert(Index == Info.sccs().size() && "more SCCs than llvm::scc_iterator");
}
#endif

SCCAnalysis::Result SCCAnalysis::run(Function &F, FunctionAnalysisManager &) {
  Result Info(&F);
#ifndef NDEBUG
  verify(Info, F);
#endif
  return Info;
}

PreservedAnalyses SCCPrinterPass::run(Function &F,
                                      FunctionAnalysisManager &FAM) {
  // A declaration has no body, hence no CFG to walk.
  if (F.isDeclaration())
    return PreservedAnalyses::all();

  auto &Info = FAM.getResult<SCCAnalysis>(F);
  OS << "SCCs for function '" << F.getName() << "' (sinks first):\n";
  unsigned Index = 0;
  for (ArrayRef<BasicBlock *> Component : Info.sccs()) {
    OS << "  SCC " << Index++ << ":";
    for (BasicBlock *BB : Component) {
      OS << ' ';
      BB->printAsOperand(OS, /*PrintType=*/false);
    }
    if (SCCAnalysis::Result::hasCycle(Component))
      OS << " (cycle)";
    OS << '\n';
  }

  // Printing changes nothing in the IR.
  return PreservedAnalyses::all();
}

} // namespace compalgo
