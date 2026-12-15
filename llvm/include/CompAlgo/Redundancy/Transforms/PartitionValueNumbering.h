//===- PartitionValueNumbering.h - Optimistic GVN by partitioning -*- C++ -*-//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Optimistic global value numbering by partition refinement (Alpern, Wegman
// and Zadeck, "AWZ"). The last lesson of layer 4, and the one that proves
// what dominator-based value numbering cannot: that two values defined in
// terms of each other around a loop are equal.
//
// 1. PESSIMISTIC VS OPTIMISTIC
// ----------------------------
// Dominator-based value numbering (DominatorValueNumbering.h, section 3)
// visits a loop header before the loop's back edge, so a phi's back-edge
// input has no number yet, and the phi gets a number of its own: different
// from everything until proven equal. So
//
//   loop:  %i = phi i32 [0, %entry], [%i.next, %loop]
//          %j = phi i32 [0, %entry], [%j.next, %loop]
//          %i.next = add i32 %i, 1
//          %j.next = add i32 %j, 1
//
// is never simplified, though %i and %j obviously step together.
//
// The optimistic assumption is the reverse: EQUAL until proven different.
// It is the move SCCP (SCCP.h) makes for constants ("unknown until proven
// overdefined"), here made for equality. Assume %i == %j; then %i.next and
// %j.next are add(%i, 1) and add(%j, 1), equal by the assumption; then the
// phis' inputs are equal on every edge, which confirms the assumption.
// Nothing contradicts it, so it holds. Values that are equal because of
// themselves can only be found this way.
//
// 2. PARTITION REFINEMENT
// -----------------------
// The values are split into *congruence classes*; values in one class are
// believed equal.
//
//   a. Start as coarse as possible: every instruction goes in one class per
//      (opcode, type, compare predicate, ...). A phi's class also has its
//      block: phis in different blocks merge different paths. Arguments,
//      constants, and instructions that touch memory or have side effects
//      (loads, calls, ...) each get a class of their own.
//   b. Refine: two members of a class whose operands are in different
//      classes, position by position, cannot be shown equal: split them.
//      (Commutative operations sort their operand classes first.)
//   c. Repeat b until no class splits. Classes only ever split, so this
//      ends.
//
// The final partition is the coarsest one in which every class is
// consistent: its members have the same operation on congruent operands.
// That is exactly "equal by induction", and so it is sound.
//
// The loop above: %i and %j start in one class (phi in %loop), %i.next and
// %j.next in another (add of i32), 0 and 1 in classes of their own. Step b
// finds nothing to split: both phis have (class of 0, class of the adds),
// both adds have (class of the phis, class of 1). Done; they are equal.
// Make it `add i32 %j, 2` and step b splits the adds (1 vs 2), and then
// the phis (different back-edge inputs).
//
// 3. FROM CLASSES TO CODE
// -----------------------
// A value may be replaced only by a member of its class that DOMINATES it
// (layer 0's DomTree). Instructions are visited in reverse postorder, so a
// dominating member is always seen first; a member with no dominating one
// in its class is kept and becomes a leader. As in local value numbering
// (LocalValueNumbering.h, section 4), the leader keeps only the poison
// flags both had. Unused instructions are left for dead code elimination.
//
// 4. THE SPEED OF REFINEMENT
// --------------------------
// Step b here rescans every class until nothing splits: O(n^2) in the
// worst case, and simple. AWZ, following Hopcroft's DFA minimization, keep
// a worklist of classes to split by and, when a class splits, only queue
// the smaller half; that gives O(n log n). Click's thesis (1995) gives the
// practical version. The answer is the same.
//
// 5. WHAT IT CANNOT DO
// --------------------
// Partitioning is purely STRUCTURAL: congruent means "same operation on
// congruent operands". So, unlike value numbering by hashing:
//
//   * no constant folding: `add 2, 3` and the constant 5 stay apart;
//   * no identities: `add %x, 0` is not %x, and `sub %x, %x` is not 0;
//   * a compare with swapped operands and predicate is not recognised.
//
// So neither algorithm is stronger: DVN folds and simplifies, partitioning
// sees through loops. Simpson's RPO algorithm (optimistic hashing, iterated
// over the loop until nothing changes) and Click's combined algorithm get
// both; LLVM's NewGVN is of that kind.
//
// 6. LIMITATIONS
// --------------
//   * No memory: loads, stores and calls are never congruent.
//   * Unreachable blocks are left alone. (Combining this with SCCP's
//     executable edges, as NewGVN does, finds more.)
//   * No partial redundancy: that was lazy code motion (LazyCodeMotion.h).
//
// References:
//   * B. Alpern, M. Wegman, F. K. Zadeck. Detecting Equality of Variables
//     in Programs. POPL 1988.
//   * C. Click. Combining Analyses, Combining Optimizations. PhD thesis,
//     Rice University, 1995.
//   * L. T. Simpson. Value-Driven Redundancy Elimination. PhD thesis, Rice
//     University, 1996.
//   * K. Cooper, L. Torczon. Engineering a Compiler, 2nd ed., chapter
//     8.5.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_REDUNDANCY_TRANSFORMS_PARTITIONVALUENUMBERING_H
#define COMPALGO_REDUNDANCY_TRANSFORMS_PARTITIONVALUENUMBERING_H

#include "llvm/IR/PassManager.h"

namespace llvm {
class Function;
} // namespace llvm

namespace compalgo {

/// Optimistic value numbering by partition refinement (section 2):
/// `opt -passes=partition-value-numbering`.
class PartitionValueNumberingPass
    : public llvm::OptionalPassInfoMixin<PartitionValueNumberingPass> {
public:
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_REDUNDANCY_TRANSFORMS_PARTITIONVALUENUMBERING_H
