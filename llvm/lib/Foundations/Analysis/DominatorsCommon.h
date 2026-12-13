//===- DominatorsCommon.h - Shared printing and checking --------*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Code shared by the two dominator analyses (DominatorsIterative.h and
// DominatorsCHK.h). Both results offer the same queries, so they print in
// exactly the same format, and one test file checks both against the same
// expected output:
//
//   Dominators for function 'diamond':
//     %entry: idom none, dom {%entry}
//     %then: idom %entry, dom {%entry %then}
//     %else: idom %entry, dom {%entry %else}
//     %join: idom %entry, dom {%entry %join}
//     dominator tree:
//       %entry
//         %then
//         %else
//         %join
//     passes: 2
//
// This header is private to lib/; it is not part of the algorithms.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_LIB_FOUNDATIONS_ANALYSIS_DOMINATORSCOMMON_H
#define COMPALGO_LIB_FOUNDATIONS_ANALYSIS_DOMINATORSCOMMON_H

#include "llvm/IR/BasicBlock.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/Function.h"
#include "llvm/Support/raw_ostream.h"

#include <cassert>

namespace compalgo {

/// Print a block as it is named in the IR, e.g. "%entry" or "%0".
inline void printBlockName(llvm::raw_ostream &OS, const llvm::BasicBlock *BB) {
  BB->printAsOperand(OS, /*PrintType=*/false);
}

/// Print Node and, indented below it, its children in the dominator tree
/// (the nodes whose idom is Node), in reverse postorder.
template <typename DomT>
void printDomSubtree(llvm::raw_ostream &OS, const DomT &Dom,
                     llvm::BasicBlock *Node, unsigned Indent) {
  OS.indent(Indent);
  printBlockName(OS, Node);
  OS << '\n';
  for (llvm::BasicBlock *Child : Dom.nodesInRPO())
    if (Dom.getIDom(Child) == Node)
      printDomSubtree(OS, Dom, Child, Indent + 2);
}

/// Print every block's idom and dominator set (in function order), the
/// dominator tree, and the number of passes the iteration took.
template <typename DomT>
void printDominators(llvm::raw_ostream &OS, llvm::Function &F,
                     const DomT &Dom) {
  OS << "Dominators for function '" << F.getName() << "':\n";
  for (llvm::BasicBlock &BB : F) {
    OS << "  ";
    printBlockName(OS, &BB);
    if (!Dom.isReachable(&BB)) {
      OS << ": unreachable\n";
      continue;
    }

    OS << ": idom ";
    if (llvm::BasicBlock *IDom = Dom.getIDom(&BB))
      printBlockName(OS, IDom);
    else
      OS << "none";

    // Listing the dominators in RPO lists them from the entry down the
    // dominator tree, ending at BB itself.
    OS << ", dom {";
    bool First = true;
    for (llvm::BasicBlock *D : Dom.nodesInRPO()) {
      if (!Dom.dominates(D, &BB))
        continue;
      if (!First)
        OS << ' ';
      First = false;
      printBlockName(OS, D);
    }
    OS << "}\n";
  }

  OS << "  dominator tree:\n";
  printDomSubtree(OS, Dom, &F.getEntryBlock(), /*Indent=*/4);
  OS << "  passes: " << Dom.getNumPasses() << '\n';
}

/// Self-check, run on every test in builds with assertions enabled, so a bug
/// shows up as an assertion failure even if a test's expected output was
/// written wrongly: compare with LLVM's own llvm::DominatorTree.
template <typename DomT>
void verifyAgainstLLVM(const DomT &Dom, llvm::Function &F) {
#ifndef NDEBUG
  llvm::DominatorTree DT(F);
  for (llvm::BasicBlock &BB : F) {
    assert(Dom.isReachable(&BB) == DT.isReachableFromEntry(&BB) &&
           "reachability disagrees with llvm::DominatorTree");
    if (!Dom.isReachable(&BB))
      continue;

    llvm::DomTreeNode *IDomNode = DT.getNode(&BB)->getIDom();
    assert(Dom.getIDom(&BB) == (IDomNode ? IDomNode->getBlock() : nullptr) &&
           "idom disagrees with llvm::DominatorTree");

    for (llvm::BasicBlock *Other : Dom.nodesInRPO())
      assert(Dom.dominates(Other, &BB) == DT.dominates(Other, &BB) &&
             "dominates() disagrees with llvm::DominatorTree");
  }
#endif
}

} // namespace compalgo

#endif // COMPALGO_LIB_FOUNDATIONS_ANALYSIS_DOMINATORSCOMMON_H
