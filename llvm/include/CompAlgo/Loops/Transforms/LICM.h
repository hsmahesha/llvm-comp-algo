//===- LICM.h - Loop-invariant code motion ----------------------*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Loop-invariant code motion (LICM): move computations whose value does not
// change from one iteration to the next out of the loop, into its
// preheader, so they run once instead of every time around. The first
// lesson of layer 5 (loops).
//
// 1. INVARIANT
// ------------
// An instruction is *loop invariant* if it computes the same value on
// every iteration. On SSA that is easy to see: it is a pure computation
// (arithmetic, compare, cast, select, getelementptr, or a load, section 4)
// and every operand is
//
//   * a constant or an argument,
//   * an instruction defined outside the loop, or
//   * itself invariant.
//
// A phi in the loop is never invariant: phis are how values change around
// the loop. Visiting the loop's blocks in reverse postorder, operands come
// before their uses (except around the back edge, through phis), so one
// sweep finds chains like
//
//   %t = mul i32 %a, %b        invariant: a and b are arguments
//   %u = add i32 %t, %c        invariant: t is (and has just been hoisted)
//
// 2. SAFE TO HOIST: SPECULATION
// -----------------------------
// The preheader runs whenever the loop is entered; a block in the loop may
// not. Hoisting code out of such a block makes it run on paths that never
// ran it: *speculation*. That is fine if either
//
//   a. it cannot trap or have side effects: add, mul, a compare, sdiv by a
//      nonzero constant other than -1 (LLVM's
//      isSafeToSpeculativelyExecute). Running it needlessly only costs
//      time; or
//   b. it would have run anyway: its block dominates every exit of the
//      loop (so every path from the preheader that leaves the loop runs
//      it), the loop has an exit, and nothing in the loop can stop
//      execution midway (a call that may not return, or may throw).
//
// In a while loop the test is in the header, so on the path that leaves at
// once only the header runs. The body does not dominate that exit, so a
// division `%a / %b` in the body fails b (and a: b might be 0); it stays.
// In a do-while loop the body is the header, which dominates every exit:
// the same division is hoisted.
//
// 3. LICM VS PRE
// --------------
// Lazy code motion (LazyCodeMotion.h, section 7) is SAFE: it never adds a
// computation to a path, so it cannot hoist out of a while loop. LICM
// speculates when that is harmless (rule a): the while loop's `a * b`,
// which PRE left in place, is hoisted here. Each does what the other does
// not: PRE removes partial redundancies anywhere, LICM speculates out of
// loops.
//
// 4. LOADS
// --------
// A load is invariant if its pointer is and nothing in the loop may write
// memory: no store, no call that may write. Without alias analysis, any
// write may change what the pointer points at. It must also pass rule b
// (or be speculatable, e.g. from an alloca, which is known to be
// dereferenceable): a load from a pointer that is only valid when the loop
// runs could fault. LLVM's LICM uses alias analysis and MemorySSA to hoist
// loads past unrelated stores, and *scalar promotion* to keep a variable
// in a register across the whole loop.
//
// 5. THE PREHEADER, AND CANONICAL LOOP FORM
// -----------------------------------------
// The preheader (NaturalLoops.h, section 1) is a block outside the loop
// whose only successor is the header, the only way in. If a loop has none
// (two edges enter the header from outside), LICM makes one: a new block
// takes over the entering edges, and the header's phis are split between
// it and the header (SplitBlockPredecessors).
//
// LLVM's LoopSimplify puts every loop in *canonical form* before loop
// passes: a preheader, a single latch, and *dedicated exits* (exit blocks
// entered only from inside the loop). LCSSA (loop-closed SSA) adds phis at
// the exits for values used after the loop, so that a loop pass changing
// a value only has to fix those phis. Hoisting needs only the preheader.
//
// 6. ORDER
// --------
// Inner loops first. An invariant hoisted out of an inner loop lands in the
// inner loop's preheader, which is inside the outer loop; processing the
// outer loop later moves it out again if it is invariant there too.
//
// 7. POISON FLAGS
// ---------------
// A hoisted `add nsw` keeps its nsw. Poison does harm only when used, and
// the uses have not moved: they see the same value as before, from a
// different place. Contrast value numbering (LocalValueNumbering.h,
// section 4), where one computation REPLACES another, and so must satisfy
// both sets of uses.
//
// 8. WHAT LLVM DOES
// -----------------
// LLVM's LICM hoists (as here) and also *sinks*: moves computations used
// only after the loop into its exits. It works on loops in canonical form
// and LCSSA, and uses alias analysis and MemorySSA for memory.
//
// 9. LIMITATIONS
// --------------
//   * No alias analysis: one write in the loop pins every load.
//   * No sinking, no scalar promotion.
//   * Loops without an exit (infinite loops) get rule a only.
//
// References:
//   * A. Aho, M. Lam, R. Sethi, J. Ullman. Compilers: Principles,
//     Techniques, and Tools, 2nd ed., section 9.5 (loop-invariant
//     computations, code motion).
//   * K. Cooper, L. Torczon. Engineering a Compiler, 2nd ed., chapter
//     10.3.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_LOOPS_TRANSFORMS_LICM_H
#define COMPALGO_LOOPS_TRANSFORMS_LICM_H

#include "llvm/IR/PassManager.h"

namespace llvm {
class Function;
} // namespace llvm

namespace compalgo {

/// Hoists loop-invariant code into preheaders (sections 1 and 2):
/// `opt -passes=loop-invariant-code-motion`.
class LICMPass : public llvm::OptionalPassInfoMixin<LICMPass> {
public:
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_LOOPS_TRANSFORMS_LICM_H
