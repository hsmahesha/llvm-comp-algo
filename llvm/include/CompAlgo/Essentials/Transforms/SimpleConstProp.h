//===- SimpleConstProp.h - Simple constant propagation on SSA ---*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Simple constant propagation on SSA: an instruction whose operands are all
// constants is computed at compile time, its uses are replaced by the
// result, and its users are looked at again, since they may now have only
// constant operands too.
//
// This is the second transform of layer 1, the companion of simple dead
// code elimination (SimpleDCE.h): both walk def-use chains with a
// worklist, and both are the simple versions of a layer 2 algorithm (sparse
// conditional constant propagation, SCCP; aggressive DCE).
//
// 1. FOLDING AND PROPAGATION
// --------------------------
// Two separate ideas, often named together:
//
//   * Constant *folding*: compute one instruction whose operands are all
//     constants. `add i32 2, 3` is 5; `icmp sgt i32 20, 10` is true.
//   * Constant *propagation*: replace the uses of the folded value by the
//     constant, so that the instructions using it may fold in turn.
//
//     %a = add i32 2, 3        fold: 5. Replace %a by 5 in %b:
//     %b = mul i32 %a, 4       now mul i32 5, 4: fold: 20.
//
// Folding is the arithmetic: the exact rules for overflow, division,
// floating point, casts, comparisons, for every type. That is a large
// table, not an algorithm, so this pass leaves it to LLVM's
// ConstantFoldInstruction(). Propagation, the worklist, is the algorithm,
// and is written here.
//
// A phi is folded by a rule of its own: it has the value of one of its
// incoming values, so if they are all the same constant, so is the phi.
// `phi i32 [ 20, %a ], [ 20, %b ]` is 20.
//
// 2. WHY SSA MAKES IT SIMPLE
// --------------------------
// Without SSA, `x = 5` may or may not be the definition that reaches a
// later read of x: there may be another assignment on some path. Knowing
// which constants reach which reads is a dataflow problem (reaching
// definitions, layer 2).
//
// In SSA, each value has one definition. If it folds to a constant, every
// use of it sees that constant, wherever it is. The uses are in the use
// list (DefUse.h): replaceAllUsesWith() rewrites them all.
//
// 3. THE ALGORITHM: A WORKLIST
// ----------------------------
//   worklist = all instructions, in program order
//   while worklist is not empty:
//     I = pop
//     C = fold(I)                  (null unless all operands are constant)
//     if C is null: continue
//     push every user of I that is not in the worklist
//     replace all uses of I by C
//     delete I if it has no side effects
//
// The users are pushed because each just got a constant operand. An
// instruction that does not fold now may fold later, when its last
// non-constant operand folds; then it is pushed again.
//
// Why a worklist rather than one pass in program order? In one pass, a
// user that comes *before* its operand is looked at too early. That
// happens with a phi in a loop header that reads a value from the loop
// body, along the back edge (see the test `back_edge`).
//
// Why "not in the worklist"? The worklist is a vector plus a set of its
// elements. Without the set, an instruction with two folded operands is
// pushed twice; if the first visit folds and deletes it, the second visit
// reads freed memory. With the set, a popped instruction is never also
// waiting further down, so deleting it is safe.
//
// Cost: every instruction folds at most once (a constant is never folded
// again), and it then pushes each of its users once: O(instructions + uses)
// pushes. The result does not depend on the order of the worklist: an
// instruction folds as soon as all its operands are constant, whatever
// order that happens in.
//
// 4. WORKED EXAMPLE
// -----------------
//   entry:
//     %a = add i32 2, 3
//     %b = mul i32 %a, 4
//     %c = icmp sgt i32 %b, 10
//     %d = add i32 %b, %x              ; %x is an argument
//     br i1 %c, label %then, label %else
//   then:  br label %join
//   else:  br label %join
//   join:
//     %p = phi i32 [ %b, %then ], [ 20, %else ]
//     %r = add i32 %p, %d
//     ret i32 %r
//
//   pop %a: add 2, 3 = 5.     Users: %b (already waiting). %a -> 5, deleted.
//   pop %b: mul 5, 4 = 20.    Users: %c, %d, %p (waiting). %b -> 20, deleted.
//   pop %c: icmp sgt 20, 10 = true. User: the br. %c -> true, deleted.
//   pop %d: add 20, %x: %x is not a constant. No fold.
//   pop the br: a branch has no value to fold.
//   pop %p: incoming 20 and 20: the same constant. %p -> 20, deleted.
//   pop %r: add 20, %d: %d is not a constant. No fold.
//   pop ret: no value.
//
//   entry:
//     %d = add i32 20, %x
//     br i1 true, label %then, label %else
//   ...
//   join:
//     %r = add i32 20, %d
//     ret i32 %r
//
// The branch is now `br i1 true`: the else side can never run. Removing it
// is not this pass's job; simplifycfg does that. And this pass does not use
// the fact either, which is its biggest limitation (section 5b).
//
// 5. WHAT SIMPLE CONSTANT PROPAGATION CANNOT DO
// ---------------------------------------------
// It is *pessimistic*: a value is assumed not constant until all its
// operands are proved constant. And it ignores control flow.
//
//   a. Constants that go around a loop. `int i = 1; while (more()) i =
//      i * 1;` keeps i equal to 1:
//
//        loop:
//          %i  = phi i32 [ 1, %entry ], [ %i2, %loop ]
//          %i2 = mul i32 %i, 1
//
//      %i folds only once %i2 is a constant, and %i2 only once %i is: each
//      waits for the other, and neither ever folds. The fix is to be
//      *optimistic*: assume every value is a constant until proved
//      otherwise ("unknown" at first, at the top of a lattice), then
//      lower values as evidence comes in. Assume %i2 unknown: %i is 1
//      (unknown values are ignored at a phi), so %i2 is 1 * 1 = 1, and
//      everything is consistent: both are 1. This is SCCP (layer 2).
//
//   b. Branches that are never taken. In
//
//        entry: %c = icmp slt i32 1, 0           ; folds to false
//               br i1 %c, label %then, label %else
//        then:  br label %join
//        else:  br label %join
//        join:  %p = phi i32 [ 2, %then ], [ 1, %else ]
//
//      %c folds to false, so then never runs and %p is always 1. But the
//      phi rule looks only at the incoming values, 2 and 1, which differ,
//      so %p stays. SCCP tracks which CFG edges can be taken and ignores
//      the incoming values of the others: the "conditional" in its name.
//
//   c. Values in memory. `store i32 5, ptr %p` then `load i32, ptr %p`:
//      the load is not folded, since its operand %p is not a constant.
//      Run SSA construction first (SSAConstruction.h) for local variables;
//      otherwise it needs memory reasoning (store-to-load forwarding, GVN).
//
//   d. Algebraic identities. `mul i32 %x, 0` is 0 and `sub i32 %x, %x` is
//      0 whatever %x is, but %x is not a constant, so this is not folding.
//      That is instruction simplification (LLVM's instsimplify and
//      instcombine).
//
//   e. Constants passed into a function. If every call passes 7 as the
//      argument %n, %n is 7, but seeing that needs all the callers:
//      interprocedural constant propagation (LLVM's ipsccp).
//
// a and b are the two classic interview examples, and the two reasons SCCP
// exists.
//
// 6. WHAT LLVM DOES
// -----------------
// LLVM no longer has a pass that does only this (an old `constprop` pass
// was removed). The folding, ConstantFoldInstruction(), is used everywhere.
// instsimplify folds and also applies identities (5d); instcombine does
// much more; sccp and ipsccp are the optimistic versions (5a, 5b, 5e).
// So the tests of this pass are checked by hand only.
//
// 7. INTERVIEW NOTES
// ------------------
// Key facts:
//   * Folding computes one instruction; propagation replaces its uses and
//     revisits its users, with a worklist.
//   * In SSA, a constant definition is constant at every use: RAUW.
//   * A phi is constant if all its incoming values are the same constant.
//   * Simple constant propagation is pessimistic and ignores branches;
//     SCCP is optimistic and tracks executable edges.
//
// Questions you may be asked:
//   * "Write constant propagation on SSA." Section 3.
//   * "Folding vs propagation?" Section 1.
//   * "Give an example it misses." 5a (the loop) or 5b (the dead branch).
//     Follow-up: "how does SCCP get it?" Optimism (a lattice starting at
//     unknown) and executable edges.
//   * "What can go wrong when folding?" Overflow rules (nsw/nuw give
//     poison), division by zero (undefined: must not be folded into a
//     trap or a crash of the compiler), floating point rounding and
//     exceptions, the target's integer widths. Hence a shared folder.
//   * "Does constant propagation delete code?" It deletes the folded
//     instructions; the code it makes dead elsewhere (e.g. the unused arm
//     of `br i1 true`) is left to DCE and simplifycfg.
//
// Common mistakes:
//   * Pushing a user that is already waiting, and deleting it twice.
//   * Deleting a folded instruction that has side effects (a call that
//     folds but also writes memory must stay; only its uses change).
//   * Folding a phi when one incoming value is a different constant, or
//     not a constant, because it comes from a block "that looks dead".
//   * Expecting `x * 0` to be folded by constant folding.
//
// REFERENCES
// ----------
//   * Cooper, Torczon. "Engineering a Compiler", chapter on scalar
//     optimizations (constant propagation; SSCP and SCCP).
//   * Wegman, Zadeck. "Constant Propagation with Conditional Branches",
//     TOPLAS 1991: simple vs sparse conditional constant propagation.
//   * LLVM: ConstantFoldInstruction() in llvm/lib/Analysis/ConstantFolding.cpp.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_ESSENTIALS_TRANSFORMS_SIMPLECONSTPROP_H
#define COMPALGO_ESSENTIALS_TRANSFORMS_SIMPLECONSTPROP_H

#include "llvm/IR/PassManager.h"

namespace llvm {
class Function;
} // namespace llvm

namespace compalgo {

/// Folds instructions with constant operands and propagates the results
/// (section 3): `opt -passes=simple-const-prop`.
class SimpleConstPropPass
    : public llvm::OptionalPassInfoMixin<SimpleConstPropPass> {
public:
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_ESSENTIALS_TRANSFORMS_SIMPLECONSTPROP_H
