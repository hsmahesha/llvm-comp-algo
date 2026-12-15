//===- ADCE.h - Aggressive dead code elimination ----------------*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Aggressive dead code elimination (ADCE): delete every instruction and
// every branch that cannot affect what the program does. It removes the two
// things simple DCE (layer 1, SimpleDCE.h, section 5) cannot: dead cycles
// and dead branches.
//
// 1. PESSIMISTIC VS OPTIMISTIC
// ----------------------------
// Simple DCE is *pessimistic*: everything is live unless proven dead, and
// "dead" means "has no uses". A value in a cycle always has a use, so it
// is never proven dead.
//
// ADCE is *optimistic*: everything is dead unless proven live. It starts
// from what is obviously useful and marks live only what that needs. A
// cycle that nothing useful reads is never reached, so it stays dead. The
// price: an optimistic algorithm must finish before it may delete anything
// (a value assumed dead may still be proven live later), so ADCE is a
// mark phase followed by a sweep phase, like a garbage collector.
//
// 2. ADCE VS LIVENESS: WHY NOT THE DATAFLOW FRAMEWORK?
// ----------------------------------------------------
// Layer 2's liveness (Liveness.h) sounds like the right tool: "is this
// value read later?" But it is the pessimistic question again. For
//
//   loop:
//     %i      = phi i32 [ 0, %entry ], [ %i.next, %loop ]
//     %i.next = add i32 %i, 1
//     %c      = call i1 @more()
//     br i1 %c, label %loop, label %exit
//
// print<liveness> reports %i.next live-out of %loop: the phi reads it. %i
// and %i.next keep each other alive. The test adce-vs-liveness.ll runs
// both passes on this loop, side by side.
//
// ADCE needs *strong* liveness (also called "faint variables"): a value is
// live only if something USEFUL reads it. That does not fit gen/kill:
// whether `add %i, 1` makes %i live depends on whether %i.next is live,
// which is only known while solving. Gen(B) cannot be computed in advance.
//
// So ADCE propagates along SSA def-use edges with a worklist: *sparse*,
// touching each instruction a few times, instead of one bitvector per
// block. SCCP (next in this layer) is the same kind of algorithm for
// constants.
//
// 3. THE ALGORITHM
// ----------------
// MARK. Start with the *roots*, the instructions that are useful on their
// own:
//   * instructions with side effects: stores, calls that may write memory
//     or not return, volatile accesses;
//   * returns, `unreachable`, and any terminator other than br and switch;
//   * the branches needed for safety (section 5).
// Then, with a worklist, until nothing new is marked:
//   a. a live instruction makes the instructions defining its operands
//      live (SSA def-use, layer 0);
//   b. a live instruction makes its block live, and a live block makes the
//      terminator of every block it is control dependent on live
//      (ControlDependence.h): the branch that decides whether useful code
//      runs is useful;
//   c. a live phi makes the terminator of each of its incoming blocks live:
//      its value arrives along those edges, so they must stay (section 4).
//
// SWEEP.
//   * Delete every instruction never marked, except terminators.
//   * A br or switch never marked decides nothing useful. Replace it by an
//     unconditional jump to one of its successors: its immediate post-
//     dominator if that is one of them (the code in between is dead),
//     otherwise the first. Remove the phi entries of the dropped edges.
//   * Delete the blocks no longer reachable from the entry.
//
// Blocks left empty (just a jump) stay; merging them is simplifycfg's job.
//
// 4. WHY A LIVE PHI KEEPS ITS INCOMING BRANCHES
// ---------------------------------------------
//   entry:  br i1 %c, label %then, label %else
//   then:   br label %join
//   else:   br label %join
//   join:   %x = phi i32 [ 1, %then ], [ 2, %else ]
//           ret i32 %x
//
// Nothing in %then or %else is live, so rule b alone would not mark the
// branch in %entry. But %x depends on WHICH way it went: deleting the
// branch would turn %x into a constant. Rule c marks the jumps in %then
// and %else; their blocks are then live, and both are control dependent on
// %entry, so rule b marks its branch.
//
// 5. CODE THAT MIGHT NOT FINISH
// -----------------------------
// Deleting dead code must not change whether the program finishes.
//
//   * Infinite loops. Post-dominance only follows paths that reach an
//     exit (ControlDependence.h, section 7), so a branch into code that
//     never exits looks like it decides nothing. Rule: the terminators of
//     blocks that cannot reach an exit, and of blocks with a successor
//     that cannot, are roots.
//   * Loops that might not terminate. A loop whose results nobody uses is
//     dead, but deleting it is only right if it would have finished:
//     `while (n != 0) n -= 2;` never ends for odd n. LLVM marks functions
//     where every loop may be assumed to finish (C++'s forward progress
//     rule) with the `mustprogress` attribute. Rule: without
//     `mustprogress`, the branch at the source of every back edge (layer 0,
//     EdgeClassification.h) is a root. Dead values inside the loop still
//     go, but the loop itself stays. With `mustprogress`, a dead loop is
//     deleted entirely.
//
// 6. WORKED EXAMPLE
// -----------------
//   entry:  br i1 %c, label %then, label %else
//   then:   %x1 = add i32 %a, 1
//           br label %join
//   else:   %x2 = mul i32 %a, 2
//           br label %join
//   join:   %x = phi i32 [ %x1, %then ], [ %x2, %else ]
//           call void @use(i32 %a)
//           ret i32 %a
//
// MARK: the roots are the call and the ret, in %join. Their operand %a is
// an argument. %join is live, and depends on no branch. Nothing else is
// marked: %x is never read by anything live.
//
// SWEEP: delete %x, %x1, %x2. The branch in %entry was never marked; its
// ipdom %join is not one of its successors, so it becomes `br label
// %then`. %else is now unreachable and is deleted:
//
//   entry:  br label %then
//   then:   br label %join
//   join:   call void @use(i32 %a)
//           ret i32 %a
//
// Simple DCE would delete %x, then %x1 and %x2, and keep the branch and
// both arms.
//
// 7. LIMITATIONS
// --------------
//   * Dead stores and calls with unknown effects stay (as in simple DCE):
//     they are roots. Removing them needs memory reasoning or inlining.
//   * Empty blocks and chains of jumps stay for simplifycfg.
//   * Blocks unreachable from the entry are deleted, whether or not ADCE
//     made them unreachable.
//   * LLVM's ADCE does the same marking, but keeps every loop unless asked
//     not to (-adce-remove-loops), and leaves deleting dead loops to
//     LoopDeletion, which also checks `mustprogress`.
//
// References:
//   * R. Cytron, J. Ferrante, B. Rosen, M. Wegman, F. Zadeck. Efficiently
//     Computing Static Single Assignment Form and the Control Dependence
//     Graph. TOPLAS 13(4), 1991, section 7.1 (dead code elimination).
//   * K. Cooper, L. Torczon. Engineering a Compiler, 2nd ed., chapter
//     10.2.1 (Mark and Sweep).
//   * llvm/lib/Transforms/Scalar/ADCE.cpp.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_SPARSE_TRANSFORMS_ADCE_H
#define COMPALGO_SPARSE_TRANSFORMS_ADCE_H

#include "llvm/IR/PassManager.h"

namespace llvm {
class Function;
} // namespace llvm

namespace compalgo {

/// Deletes dead instructions and dead branches by mark and sweep
/// (section 3): `opt -passes=aggressive-dce`. (Not `adce`: that name is
/// LLVM's own ADCE, which opt finds before any plugin pass.)
class ADCEPass : public llvm::OptionalPassInfoMixin<ADCEPass> {
public:
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_SPARSE_TRANSFORMS_ADCE_H
