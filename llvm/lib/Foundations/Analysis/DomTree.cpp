//===- DomTree.cpp - The dominator tree as a data structure ---------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Pass wrappers around DomTree. The data structure itself, with the
// explanation, is in include/CompAlgo/Foundations/Analysis/DomTree.h.
//
// DomTreeAnalysis builds the tree from the idoms computed by
// CHKDominatorsAnalysis; this is how one analysis uses another in LLVM's
// pass manager. DomTreePrinterPass prints the tree with each node's level
// and DFS interval, which is what the lit tests check:
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes='print<dom-tree>' \
//         -disable-output test.ll
//   Dominator tree for function 'diamond':
//     %entry  level 0  [0, 7]
//       %else  level 1  [1, 2]
//       %then  level 1  [3, 4]
//       %join  level 1  [5, 6]
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Foundations/Analysis/DomTree.h"
#include "CompAlgo/Foundations/Analysis/DominatorsCHK.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/Function.h"
#include "llvm/Support/raw_ostream.h"

using namespace llvm;

namespace compalgo {

AnalysisKey DomTreeAnalysis::Key;

#ifndef NDEBUG
/// Self-check, run on every test in builds with assertions enabled, so a bug
/// shows up as an assertion failure even if a test's expected output was
/// written wrongly: compare every query with LLVM's llvm::DominatorTree.
static void verify(const DomTreeAnalysis::Result &Tree, Function &F) {
  DominatorTree DT(F);
  for (BasicBlock *A : Tree.nodesInRPO()) {
    DomTreeNode *LLVMNode = DT.getNode(A);
    assert(Tree.getLevel(A) == LLVMNode->getLevel() &&
           "level disagrees with llvm::DominatorTree");
    assert(Tree.children(A).size() == range_size(LLVMNode->children()) &&
           "number of children disagrees with llvm::DominatorTree");
    for (BasicBlock *B : Tree.nodesInRPO()) {
      assert(Tree.dominates(A, B) == DT.dominates(A, B) &&
             "dominates() disagrees with llvm::DominatorTree");
      assert(Tree.findNearestCommonDominator(A, B) ==
                 DT.findNearestCommonDominator(A, B) &&
             "nearest common dominator disagrees with llvm::DominatorTree");
    }
  }
}
#endif

DomTreeAnalysis::Result DomTreeAnalysis::run(Function &F,
                                             FunctionAnalysisManager &FAM) {
  // Build the tree from the idoms of part 2 (CHK).
  Result Tree(FAM.getResult<CHKDominatorsAnalysis>(F));
#ifndef NDEBUG
  verify(Tree, F);
#endif
  return Tree;
}

PreservedAnalyses DomTreePrinterPass::run(Function &F,
                                          FunctionAnalysisManager &FAM) {
  // A declaration has no body, hence no CFG.
  if (F.isDeclaration())
    return PreservedAnalyses::all();

  auto &Tree = FAM.getResult<DomTreeAnalysis>(F);
  OS << "Dominator tree for function '" << F.getName() << "':\n";

  // Sorting the nodes by DFSIn lists them in the order the DFS entered them,
  // i.e. each node right before its subtree: exactly the order in which to
  // print an indented tree, with no recursion needed.
  SmallVector<BasicBlock *> Nodes(Tree.nodesInRPO());
  sort(Nodes, [&](BasicBlock *A, BasicBlock *B) {
    return Tree.getDFSIn(A) < Tree.getDFSIn(B);
  });
  for (BasicBlock *BB : Nodes) {
    OS.indent(2 + 2 * Tree.getLevel(BB));
    BB->printAsOperand(OS, /*PrintType=*/false);
    OS << "  level " << Tree.getLevel(BB) << "  [" << Tree.getDFSIn(BB) << ", "
       << Tree.getDFSOut(BB) << "]\n";
  }

  // Printing changes nothing in the IR.
  return PreservedAnalyses::all();
}

} // namespace compalgo
