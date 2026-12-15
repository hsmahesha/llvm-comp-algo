//===- DominatorValueNumbering.cpp - Value numbering on the dom tree ------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Dominator-based value numbering. The explanation, with a worked example,
// is in include/CompAlgo/Redundancy/Transforms/DominatorValueNumbering.h;
// the numbering itself is in ValueNumbering.cpp, shared with local value
// numbering.
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes=dom-value-numbering \
//         -S test.ll
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Redundancy/Transforms/DominatorValueNumbering.h"
#include "CompAlgo/Foundations/Analysis/DomTree.h"
#include "CompAlgo/Redundancy/Transforms/ValueNumbering.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/IR/Function.h"

#ifndef NDEBUG
#include "llvm/IR/Verifier.h"
#include "llvm/Support/raw_ostream.h"
#endif

using namespace llvm;

namespace compalgo {

namespace {

/// Section 1: visit \p BB, then the blocks it dominates, then close its
/// scope. Recursion is fine for teaching; a production pass would use an
/// explicit stack, as dominator trees can be very deep.
bool visitSubtree(BasicBlock *BB, const DomTree<BasicBlock *> &DT,
                  ValueNumbering &VN) {
  // Section 4: keep remembered loads only across a straight edge.
  BasicBlock *Parent = DT.getIDom(BB);
  VN.enterScope(/*KeepMemory=*/Parent && BB->getSinglePredecessor() == Parent);

  bool Changed = false;
  // make_early_inc_range: visit() may delete the current instruction.
  for (Instruction &I : make_early_inc_range(*BB))
    Changed |= VN.visit(I);
  for (BasicBlock *Child : DT.children(BB))
    Changed |= visitSubtree(Child, DT, VN);

  VN.exitScope();
  return Changed;
}

} // namespace

PreservedAnalyses
DominatorValueNumberingPass::run(Function &F, FunctionAnalysisManager &FAM) {
  auto &DT = FAM.getResult<DomTreeAnalysis>(F);
  ValueNumbering VN(F.getDataLayout(), &DT);
  // Unreachable blocks are not in the tree, and are left alone.
  bool Changed = visitSubtree(DT.getRoot(), DT, VN);

#ifndef NDEBUG
  assert(!verifyFunction(F, &errs()) && "DVN produced invalid IR");
#endif
  if (!Changed)
    return PreservedAnalyses::all();
  // Only instructions inside blocks changed; the CFG did not.
  PreservedAnalyses PA;
  PA.preserveSet<CFGAnalyses>();
  return PA;
}

} // namespace compalgo
