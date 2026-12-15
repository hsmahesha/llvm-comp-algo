//===- DominatorValueNumbering.h - Value numbering on the dom tree -*- C++ -*-//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Dominator-based value numbering (DVNT, Briggs, Cooper and Simpson): local
// value numbering (LocalValueNumbering.h) extended from one block to the
// whole function, by walking the dominator tree.
//
// 1. THE IDEA
// -----------
// Local value numbering forgets everything at the end of a block. But if
// block D dominates block B, every path to B runs through D, so whatever
// D computed is already available in B and can be reused there. So:
//
//   visit(B):
//     open a scope                    -- B's additions go in it
//     number B's instructions         -- exactly as in LVN, but the
//                                     -- table also holds those of every
//                                     -- block that dominates B
//     for each child C of B in the dominator tree: visit(C)
//     close the scope                 -- undo B's additions
//
// Visiting the tree in preorder means that when B is visited, the table
// holds the expressions of B's dominators, and NOTHING ELSE: a sibling's
// expressions were undone when the sibling's scope was closed. That is
// exactly what makes a replacement safe: a leader always dominates what
// it replaces (checked in builds with assertions enabled).
//
// 2. THE SCOPED TABLE
// -------------------
// A scope is an undo log: every key added to the table is also pushed on
// a log, and closing a scope pops the log back to where the scope began,
// erasing those keys (ValueNumbering.cpp). LLVM has this ready-made as
// llvm::ScopedHashTable, which EarlyCSE uses.
//
// Only the expression table is scoped. A value's *number* is a fact about
// the value ("equal to everything else with this number") and stays true
// everywhere, so it is never undone.
//
// 3. PHIS
// -------
// A phi's inputs are values from its predecessors, numbered (if visited)
// like anything else. Two easy cases:
//
//   * Meaningless: every input has the same number. `phi [%x, %A], [%x, %B]`
//     is just %x (which, being an input on every edge, dominates the phi).
//   * Redundant: two phis of the same block whose inputs have the same
//     numbers, edge by edge, are equal. The key is (block, input numbers in
//     predecessor order); the block is part of it, because phis in
//     different blocks merge different paths.
//
// The hard case is a loop. A loop header is visited before its latch (the
// header dominates the latch), so a phi's back-edge input has no number
// yet. The phi then gets a new number of its own: the *pessimistic*
// assumption that it is different from everything. So two identical loop
// counters
//
//   %i = phi i32 [0, %entry], [%i.next, %loop]
//   %j = phi i32 [0, %entry], [%j.next, %loop]
//   %i.next = add i32 %i, 1
//   %j.next = add i32 %j, 1
//
// are never found equal: %i and %j get different numbers, so %i.next and
// %j.next do too. Proving them equal needs the *optimistic* assumption
// "equal until proven different", the same move SCCP makes for constants;
// that is optimistic GVN by partitioning, at the end of this layer.
//
// 4. MEMORY ACROSS BLOCKS
// -----------------------
// Remembered loads (LVN section 3) are NOT safe along every dominator edge.
// If A dominates the join J of a diamond A -> {B, C} -> J, then a store in
// B runs before J on one path, although B does not dominate J. So
// "dominates" is not enough for memory: no block between the two may
// write. The simple safe rule, the one EarlyCSE uses: a block keeps its
// parent's remembered loads only if its single predecessor IS its parent
// in the dominator tree (a straight edge, nothing in between). Any other
// block starts with no remembered loads. Expressions do not need this
// rule: they do not depend on memory.
//
// 5. WORKED EXAMPLE
// -----------------
//   entry:  %t1 = add %a, %b             new: (add a b) -> v1, leader %t1
//           br %c, %then, %else
//   then:   %t2 = add %b, %a             in the table: = %t1
//   else:   %t3 = add %a, %b             %then's scope was closed, but
//                                        %entry's is still open: = %t1
//           %u  = mul %t3, 2             new in %else's scope
//   join:   %p  = phi [%t2, %then],      both inputs are now %t1:
//                     [%t3, %else]       meaningless, = %t1
//           %w  = mul %t1, 2             %else does not dominate %join, so
//                                        its (mul v1 2) was undone: new
//
// 6. WHAT IT STILL MISSES
// -----------------------
//   * An expression computed in both arms of a diamond but not before it:
//     neither arm dominates the join, so the join's copy stays. It is
//     *partially* redundant along each arm, and fully redundant only taken
//     together: partial redundancy elimination (next lesson) catches it.
//   * Loop phis (section 3): optimistic GVN.
//   * No alias analysis (LVN section 3), and a conservative memory rule
//     across blocks (section 4).
//
// 7. WHAT LLVM DOES
// -----------------
// EarlyCSE is this algorithm: a scoped hash table over the dominator tree,
// with the same straight-edge rule for memory (plus MemorySSA, when asked,
// to do better). GVN is heavier: it adds load PRE and memory dependence
// analysis. NewGVN is the optimistic, partitioning kind.
//
// References:
//   * P. Briggs, K. Cooper, L. Simpson. Value Numbering. Software: Practice
//     and Experience 27(6), 1997. (DVNT.)
//   * K. Cooper, L. Torczon. Engineering a Compiler, 2nd ed., chapter
//     8.5.2 (dominator-based value numbering).
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_REDUNDANCY_TRANSFORMS_DOMINATORVALUENUMBERING_H
#define COMPALGO_REDUNDANCY_TRANSFORMS_DOMINATORVALUENUMBERING_H

#include "llvm/IR/PassManager.h"

namespace llvm {
class Function;
} // namespace llvm

namespace compalgo {

/// Replaces redundant computations over the dominator tree (section 1):
/// `opt -passes=dom-value-numbering`.
class DominatorValueNumberingPass
    : public llvm::OptionalPassInfoMixin<DominatorValueNumberingPass> {
public:
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_REDUNDANCY_TRANSFORMS_DOMINATORVALUENUMBERING_H
