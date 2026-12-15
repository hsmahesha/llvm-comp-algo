//===- LocalValueNumbering.cpp - Value numbering in one block -------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Local value numbering. The explanation, with a worked example, is in
// include/CompAlgo/Redundancy/Transforms/LocalValueNumbering.h. The
// numbering itself is in ValueNumbering.cpp, shared with dominator-based
// value numbering; here every block gets a scope of its own.
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes=local-value-numbering \
//         -S test.ll
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Redundancy/Transforms/LocalValueNumbering.h"
#include "CompAlgo/Redundancy/Transforms/ValueNumbering.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/IR/Function.h"

#ifndef NDEBUG
#include "llvm/IR/Verifier.h"
#include "llvm/Support/raw_ostream.h"
#endif

using namespace llvm;

namespace compalgo {

PreservedAnalyses LocalValueNumberingPass::run(Function &F,
                                               FunctionAnalysisManager &) {
  ValueNumbering VN(F.getDataLayout(), /*DT=*/nullptr);
  bool Changed = false;
  for (BasicBlock &BB : F) {
    // Section 1: the table starts empty in every block.
    VN.enterScope(/*KeepMemory=*/false);
    // make_early_inc_range: visit() may delete the current instruction.
    for (Instruction &I : make_early_inc_range(BB))
      Changed |= VN.visit(I);
    VN.exitScope();
  }

#ifndef NDEBUG
  assert(!verifyFunction(F, &errs()) && "LVN produced invalid IR");
#endif
  if (!Changed)
    return PreservedAnalyses::all();
  // Only instructions inside blocks changed; the CFG did not.
  PreservedAnalyses PA;
  PA.preserveSet<CFGAnalyses>();
  return PA;
}

} // namespace compalgo
