//===- CleanCFG.h - Removing useless control flow ---------------*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Cooper and Torczon's *Clean*: remove the empty blocks and useless
// branches that other passes leave behind.
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes=clean-cfg -S test.ll
//
// 1. WHERE USELESS CONTROL FLOW COMES FROM
// ---------------------------------------
// Passes that decide branches (SCCP, range-check folding, jump threading)
// leave `br true, A, B`; dead code elimination empties blocks; splitting
// edges (critical edges, preheaders) adds blocks that only jump. Each
// costs a jump at run time and hides straight-line code from local
// optimizations. Clean removes them; LLVM's SimplifyCFG does this and
// much more, and runs many times in the pipeline.
//
// 2. THE TRANSFORMATIONS
// ----------------------
//   0. Fold a constant branch:  br true, A, B      =>  br A
//      (B loses a predecessor: its phis lose that entry.)
//   1. Fold a redundant branch: br c, A, A         =>  br A
//   2. Remove an empty block:   P -> B -> S, B only `br S`
//                               =>  P -> S
//      S's phis get B's entry once for every predecessor of B.
//   3. Combine blocks:          B ends in `br C`, C's only predecessor is B
//                               =>  one block (C's phis have one entry:
//                               they are that value)
//   4. Hoist a branch:          B ends in `br C`, C only `br c, X, Y`
//                               =>  B ends in `br c, X, Y` itself
//                               (c is defined above C, so above B too)
//   and remove blocks no path from the entry reaches.
//
// Each one removes a block, an edge or a branch, so applying them until
// none applies ends. Cooper and Torczon walk the blocks in postorder, so
// that a block is cleaned after its successors and chains of empty blocks
// collapse in one sweep; any order reaches the same end here.
//
// 3. WHAT SSA ADDS: PHIS
// ----------------------
// The original Clean is for code without phis. With them, 2 and 4 must
// not give a phi two entries for one predecessor with different values:
// if P already jumps to S directly and through B, S's phi would need
// both "the value from P" and "the value from B" as its entry for P.
// When those differ, the block stays; when they are the same, P just
// gets two edges to S (and rule 1 folds them). (The value from B is
// defined above B, so it is available at the end of every predecessor
// of B.)
//
// 4. AGAINST CANONICAL LOOP FORM
// ------------------------------
// Rule 2 removes a preheader, rule 3 can merge a latch into the header:
// cleaning undoes canonicalize-loops (LoopSimplify.h). That is fine; loop
// passes run canonicalize-loops first. LLVM's SimplifyCFG keeps loop
// headers' preheaders when asked to, for the same reason.
//
// References:
//   * K. Cooper, L. Torczon. Engineering a Compiler, section 10.2 (Clean).
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_ESSENTIALS_TRANSFORMS_CLEANCFG_H
#define COMPALGO_ESSENTIALS_TRANSFORMS_CLEANCFG_H

#include "llvm/IR/PassManager.h"

namespace llvm {
class Function;
} // namespace llvm

namespace compalgo {

/// Section 2, until nothing applies. Returns true if \p F changed.
bool cleanCFG(llvm::Function &F);

class CleanCFGPass : public llvm::OptionalPassInfoMixin<CleanCFGPass> {
public:
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_ESSENTIALS_TRANSFORMS_CLEANCFG_H
