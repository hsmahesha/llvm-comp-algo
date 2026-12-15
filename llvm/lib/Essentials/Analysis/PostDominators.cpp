//===- PostDominators.cpp - Post-dominators on the reverse CFG ------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Builds the reverse CFG and runs the layer 0 dominator code on it. The
// explanation, with a worked example, is in
// include/CompAlgo/Essentials/Analysis/PostDominators.h; the section
// numbers below refer to it.
//
// PostDominatorsPrinterPass prints the tree, each block indented under its
// immediate post-dominator, then the blocks that never reach an exit; this
// is what the lit tests check:
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes='print<post-dom>' \
//         -disable-output test.ll
//   Post-dominator tree for function 'worked_example':
//     <virtual exit>
//       %early
//       %join
//         %then
//       %else
//       %entry
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Essentials/Analysis/PostDominators.h"
#include "CompAlgo/Foundations/Analysis/DominatorsCHK.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/Analysis/PostDominators.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Function.h"
#include "llvm/Support/raw_ostream.h"

using namespace llvm;

namespace compalgo {

/// Section 3: one node per block plus the virtual exit; every CFG edge
/// turned around; an edge from the virtual exit to every block without
/// successors (problem a).
ReverseCFG::ReverseCFG(Function &F) {
  Nodes.push_back(std::make_unique<Node>()); // The virtual exit.
  for (BasicBlock &BB : F) {
    Nodes.push_back(std::make_unique<Node>());
    Nodes.back()->Block = &BB;
    NodeFor[&BB] = Nodes.back().get();
  }

  Node *Exit = getExit();
  for (BasicBlock &BB : F) {
    Node *N = getNode(&BB);
    // `ret` and `unreachable` blocks: both are ways out of the function.
    if (succ_empty(&BB)) {
      Exit->Succs.push_back(N);
      N->Preds.push_back(Exit);
    }
    // The CFG edge BB -> Succ becomes the reverse edge Succ -> BB.
    for (BasicBlock *Succ : successors(&BB)) {
      Node *S = getNode(Succ);
      S->Succs.push_back(N);
      N->Preds.push_back(S);
    }
  }
}

/// The whole algorithm: dominators of the reverse CFG (CHK, layer 0), turned
/// into a tree (DomTree, layer 0). Nothing here is specific to
/// post-dominance; the reverse CFG is.
PostDomTree::PostDomTree(Function &F)
    : RCFG(F), Tree(CHKDominators<ReverseCFG *>(&RCFG)) {}

AnalysisKey PostDominatorsAnalysis::Key;

#ifndef NDEBUG
/// Self-check, run on every test in builds with assertions enabled, so a bug
/// shows up as an assertion failure even if a test's expected output was
/// written wrongly: compare with LLVM's llvm::PostDominatorTree.
static void verify(const PostDomTree &PDT, Function &F) {
  // With a block that never reaches an exit, LLVM adds a fake edge from the
  // virtual exit, which changes some answers (section 3, problem b).
  // Compare only when there is none.
  for (BasicBlock &BB : F)
    if (!PDT.reachesExit(&BB))
      return;

  PostDominatorTree LLVMPDT(F);
  for (BasicBlock &A : F) {
    DomTreeNode *IPDomNode = LLVMPDT.getNode(&A)->getIDom();
    // LLVM's virtual root is a tree node whose block is null, like ours.
    assert(PDT.getIPDom(&A) == IPDomNode->getBlock() &&
           "ipdom disagrees with llvm::PostDominatorTree");
    for (BasicBlock &B : F)
      assert(PDT.postDominates(&A, &B) == LLVMPDT.dominates(&A, &B) &&
             "postDominates() disagrees with llvm::PostDominatorTree");
  }
}
#endif

PostDominatorsAnalysis::Result
PostDominatorsAnalysis::run(Function &F, FunctionAnalysisManager &) {
  Result PDT(F);
#ifndef NDEBUG
  verify(PDT, F);
#endif
  return PDT;
}

PreservedAnalyses PostDominatorsPrinterPass::run(Function &F,
                                                 FunctionAnalysisManager &FAM) {
  // A declaration has no body, hence no CFG.
  if (F.isDeclaration())
    return PreservedAnalyses::all();

  const PostDomTree &PDT = FAM.getResult<PostDominatorsAnalysis>(F);
  const DomTree<ReverseCFG::Node *> &Tree = PDT.tree();
  OS << "Post-dominator tree for function '" << F.getName() << "':\n";

  // Sorted by DFSIn, each node comes right before its subtree: the order in
  // which to print an indented tree (as in DomTree.cpp).
  SmallVector<ReverseCFG::Node *> Nodes(Tree.nodesInRPO());
  sort(Nodes, [&](ReverseCFG::Node *A, ReverseCFG::Node *B) {
    return Tree.getDFSIn(A) < Tree.getDFSIn(B);
  });
  for (ReverseCFG::Node *N : Nodes) {
    OS.indent(2 + 2 * Tree.getLevel(N));
    if (N->Block)
      N->Block->printAsOperand(OS, /*PrintType=*/false);
    else
      OS << "<virtual exit>";
    OS << '\n';
  }

  // Problem b: the blocks with no path to an exit, in function order.
  bool First = true;
  for (BasicBlock &BB : F) {
    if (PDT.reachesExit(&BB))
      continue;
    OS << (First ? "  never reach an exit:" : "") << ' ';
    First = false;
    BB.printAsOperand(OS, /*PrintType=*/false);
  }
  if (!First)
    OS << '\n';

  // Printing changes nothing in the IR.
  return PreservedAnalyses::all();
}

} // namespace compalgo
