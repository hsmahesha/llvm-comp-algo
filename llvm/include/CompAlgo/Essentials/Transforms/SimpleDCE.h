//===- SimpleDCE.h - Simple dead code elimination on SSA --------*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Simple dead code elimination (DCE) on SSA: delete every instruction whose
// result nobody uses and that does nothing else, then repeat for the
// instructions that this made dead.
//
// This is the first transform of layer 1. It needs only the def-use chains
// of layer 0 (DefUse.h): in SSA, "nobody uses this value" is a check of one
// use list.
//
// 1. WHAT IS DEAD CODE?
// ---------------------
// An instruction is *dead* if removing it cannot change what the program
// does. The simple, safe test used here: an instruction is dead if
//
//   * its result has no uses, and
//   * it has no side effects: it does not write memory, cannot throw, and
//     always returns (a call that might loop forever is not deletable), and
//   * it is not a terminator (`br`, `ret`, ...): those shape the CFG, and
//     deleting one breaks it.
//
// Dead code is rarely written by hand. It is left behind by other passes:
// after constant propagation, a computation whose result was folded into a
// constant; after inlining, the parts of the callee whose results the
// caller ignores; after SSA construction, phis nobody reads. Almost every
// pipeline runs some DCE after each of them.
//
// 2. WHY SSA MAKES IT SIMPLE
// --------------------------
// Without SSA, a variable is assigned in many places, and whether an
// assignment `x = ...` is dead depends on whether some later read of x can
// see it: a dataflow question (liveness, layer 2) over the whole function.
//
// In SSA each value has one definition, and its uses are in its use list
// (DefUse.h). "Is this result used?" is `use_empty()`, O(1). No dataflow is
// needed.
//
// The pass reads LLVM's own use lists, not the chains that DefUse.h builds.
// A transform changes the IR as it goes, and LLVM updates its use lists on
// every change; chains computed once, before the first deletion, would be
// out of date right after it.
//
// 3. THE ALGORITHM: A WORKLIST
// ----------------------------
// Deleting a dead instruction removes its uses of its operands, and an
// operand may then have no uses left: it becomes dead too. So:
//
//   worklist = all dead instructions
//   while worklist is not empty:
//     I = pop
//     for each operand Op of I that is an instruction:  (each Op once)
//       remember Op
//     delete I                       (this drops I's uses of its operands)
//     for each remembered Op:
//       if Op is now dead: push Op
//
// Why each instruction is pushed at most once: it is pushed when its last
// use goes away, and that happens only once. A seed has no uses, so no
// deletion can push it again. The one trap is an instruction that uses the
// same operand twice (`mul %x, %x`): Op must be remembered only once, or
// it is pushed twice and deleted twice (a crash). Hence a set.
//
// Cost: every instruction is pushed and deleted at most once, and every
// operand is looked at once: O(instructions + operands).
//
// Why not just one pass over the function? Walking blocks backward catches
// a chain inside one block (the user is deleted before its operand is
// looked at), but not values used in a later block reached by a back edge,
// or in a phi. The worklist does not care about order.
//
// 4. WORKED EXAMPLE
// -----------------
//   entry:
//     %x = add i32 %a, %b      ; used only by %y
//     %y = mul i32 %x, %x      ; used by nobody
//     %z = sub i32 %a, %b      ; returned
//     call void @log()         ; may write memory: a side effect
//     ret i32 %z
//
// Seeds: %y (no uses, no side effects). Not %x (used by %y), not %z (used
// by ret), not the call (side effect), not ret (terminator).
//   pop %y: remember {%x} (once, though it is used twice); delete %y.
//           %x now has no uses: push %x.
//   pop %x: its operands %a, %b are arguments, not instructions; delete %x.
//   Worklist empty. Left: %z, the call, ret.
//
// 5. WHAT SIMPLE DCE CANNOT REMOVE
// --------------------------------
// The test "no uses" is about the value's uses, not about whether any of
// them matter. Here is where that is not enough.
//
//   a. Dead cycles. A loop counter that is only used to update itself:
//
//        loop:
//          %i      = phi i32 [ 0, %entry ], [ %i.next, %loop ]
//          %i.next = add i32 %i, 1
//          %c      = call i1 @more()
//          br i1 %c, label %loop, label %exit
//
//      Nothing outside the loop reads %i, so both are useless. But %i is
//      used by %i.next, and %i.next by %i: neither has an empty use list,
//      so neither is ever deleted. Simple DCE asks "is it unused?" and the
//      answer is no for every value in a cycle.
//      The fix turns the question around: assume everything is dead, mark
//      as live what has a side effect (stores, calls, returns), then mark
//      live the operands of everything live, until nothing changes; delete
//      what was never marked. %i and %i.next are never marked. This is
//      mark-sweep DCE, and with control dependence it is aggressive DCE
//      (ADCE, layer 2).
//
//   b. Dead branches. For `if (c) x = 1; else x = 2;` with x never read,
//      the phi of x is deleted, but the `br i1 %c` and the two empty arms
//      stay: a branch is a terminator, and %c is used by it. Removing
//      control flow needs to know which branches decide anything that
//      matters: control dependence (ADCE, layer 2), and simplifycfg to
//      clean up the empty blocks.
//
//   c. Dead stores. `store i32 1, ptr %p` writes memory, so it has a side
//      effect and stays, even when nothing ever reads %p again. Knowing that
//      needs reasoning about memory: dead store elimination, or for local
//      variables, promoting them to SSA first (SSAConstruction.h).
//
//   d. Calls to unknown functions. `call i32 @f()` with an unused result
//      stays: @f might write memory or never return. It goes only when @f
//      is known to be harmless (attributes such as `memory(none) nounwind
//      willreturn`), or after inlining.
//
// So simple DCE is cheap and safe, and it is run often, but it is not the
// whole story. Interviewers like to ask exactly for example a.
//
// 6. WHAT LLVM DOES
// -----------------
// LLVM's `dce` pass is this algorithm, with isInstructionTriviallyDead()
// as the test of section 1 (it handles a few more intrinsics specially).
// The same deletion is done on the side by many passes (instcombine,
// simplifycfg, ...), through RecursivelyDeleteTriviallyDeadInstructions().
// `adce` is the mark-sweep version with control dependence (section 5,
// a and b). The test for this pass runs `dce` on the same input and
// checks that it gives the same result.
//
// 7. INTERVIEW NOTES
// ------------------
// Key facts:
//   * Dead: no uses, no side effects, not a terminator.
//   * In SSA the use test is O(1); a worklist propagates deadness to
//     operands; total O(instructions + operands).
//   * Simple DCE cannot remove cycles of useless values, dead branches or
//     dead stores (section 5).
//   * Mark-sweep (assume dead, prove live from side effects) removes
//     cycles; ADCE adds control dependence to also remove branches.
//
// Questions you may be asked:
//   * "Write dead code elimination on SSA." Section 3; mention the
//     duplicate operand.
//   * "Why a worklist? Why not one pass?" Deleting one instruction makes
//     its operands dead; one forward pass misses them, and a backward pass
//     misses values used across a back edge.
//   * "Give an example simple DCE misses." Section 5a, the loop counter.
//     Follow-up: "how do you fix it?" Mark-sweep from the side effects.
//   * "Can you delete an unused call? An unused load?" A call only if it
//     has no side effects and always returns; a non-volatile load yes, a
//     volatile load no.
//   * "Why is DCE easier on SSA?" Section 2.
//
// Common mistakes:
//   * Deleting instructions with side effects because their result is
//     unused (stores, calls, volatile loads).
//   * Pushing an operand twice when it is used twice, then deleting it
//     twice.
//   * Erasing an instruction while iterating over its block with a plain
//     iterator; collect first, or advance the iterator before erasing.
//   * Deleting a terminator, or deleting a phi without noticing it is
//     used by another phi in a cycle (it is not dead then: it has a use).
//
// REFERENCES
// ----------
//   * Cooper, Torczon. "Engineering a Compiler", chapter on scalar
//     optimizations (eliminating useless code; mark-sweep "Dead").
//   * Cytron et al. "Efficiently Computing Static Single Assignment Form and
//     the Control Dependence Graph", TOPLAS 1991, section on dead code
//     elimination.
//   * LLVM: llvm/lib/Transforms/Scalar/DCE.cpp, and
//     isInstructionTriviallyDead() in llvm/lib/Transforms/Utils/Local.cpp.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_ESSENTIALS_TRANSFORMS_SIMPLEDCE_H
#define COMPALGO_ESSENTIALS_TRANSFORMS_SIMPLEDCE_H

#include "llvm/IR/PassManager.h"

namespace llvm {
class Function;
} // namespace llvm

namespace compalgo {

/// Deletes dead instructions (section 1) by a worklist (section 3):
/// `opt -passes=simple-dce`.
class SimpleDCEPass : public llvm::OptionalPassInfoMixin<SimpleDCEPass> {
public:
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_ESSENTIALS_TRANSFORMS_SIMPLEDCE_H
