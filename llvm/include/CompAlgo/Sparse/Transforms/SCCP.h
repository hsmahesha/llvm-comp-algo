//===- SCCP.h - Sparse conditional constant propagation ---------*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Sparse conditional constant propagation (SCCP, Wegman and Zadeck): find
// the values that are constant on every execution, and the branches that
// can never be taken, at the same time. It does the two things simple
// constant propagation (layer 1, SimpleConstProp.h, section 5) cannot:
//
//   a. constants carried around a loop, and
//   b. phis fed by branches that are never taken.
//
// "Sparse": it propagates along SSA def-use edges, like ADCE (ADCE.h).
// "Conditional": it only believes code that can run.
//
// 1. THE LATTICE
// --------------
// Each SSA value has one of three states:
//
//          unknown          (top) no evidence yet: may still be any constant
//       /   |   |   \
//     ... -1    0    1 ...  a constant c
//       \   |   |   /
//        overdefined        (bottom) not a constant: two different values
//                           seen, or something we cannot know (an argument,
//                           a call, a load)
//
// The *meet* combines what two sources say about one value (at a phi):
//
//   unknown ⊓ x           = x          (no evidence changes nothing)
//   c ⊓ c                 = c
//   c ⊓ d, c != d         = overdefined
//   overdefined ⊓ x       = overdefined
//
// Values only move DOWN the lattice, and it has three levels, so a value
// changes at most twice. That is why SCCP ends, and why its cost is
// proportional to the number of CFG edges plus SSA uses.
//
// 2. OPTIMISTIC VS PESSIMISTIC
// ----------------------------
// Simple constant propagation is pessimistic: a value is not constant until
// all its operands are proved constant. In a loop,
//
//   loop:
//     %i  = phi i32 [ 1, %entry ], [ %i2, %loop ]
//     %i2 = mul i32 %i, 1
//
// %i waits for %i2 and %i2 waits for %i: neither is ever proved.
//
// SCCP is optimistic: every value starts as unknown, which the meet
// ignores. %i is 1 ⊓ unknown = 1, so %i2 is 1 * 1 = 1, and then %i is
// 1 ⊓ 1 = 1: consistent, so both are 1. Optimism needs the whole solve to
// finish before anything is changed, as in ADCE.
//
// 3. THE "CONDITIONAL": EXECUTABLE EDGES
// --------------------------------------
// SCCP also tracks which CFG edges can be taken. An edge is *executable*
// once its branch is seen to take it; a block is executable once one of
// its incoming edges is (the entry block is from the start).
//
//   * Only instructions in executable blocks are evaluated.
//   * A phi meets only the incoming values on executable edges.
//   * A branch makes executable only the edges its condition allows:
//       condition unknown      no edge yet
//       condition constant     the one edge it selects
//       condition overdefined  every edge
//
// The two halves feed each other. A constant condition keeps an edge
// unexecutable, which keeps a value out of a phi, which keeps the phi
// constant, which may decide another branch.
//
// 4. THE ALGORITHM: TWO WORKLISTS
// -------------------------------
//   mark the entry block executable; evaluate its instructions
//   while either worklist is not empty:
//     CFG worklist: an edge P -> S just became executable.
//       If S was not executable: it is now; evaluate all of S.
//       Otherwise: re-evaluate only S's phis (they have a new input).
//     SSA worklist: value V just moved down the lattice.
//       Re-evaluate every user of V that is in an executable block.
//
// Evaluating an instruction:
//   * a phi: the meet of its inputs on executable edges;
//   * a branch or switch: section 3;
//   * a binary operator, cast, compare or select: overdefined if any
//     operand is; unknown if any operand is; otherwise fold it with LLVM's
//     constant folder (ConstantFolding.h), the same folding as simple
//     constant propagation;
//   * anything else with a value (call, load, alloca, ...): overdefined.
//
// When it changes an instruction's state, it puts the instruction on the
// SSA worklist; when it makes an edge executable, the edge goes on the CFG
// worklist.
//
// 5. WHY BOTH AT ONCE: MORE THAN ITS PARTS
// ----------------------------------------
// One could run constant propagation, then remove dead branches, and
// repeat. SCCP finds strictly more, because inside a loop each half needs
// the other's answer before it has it. The worked example (section 7) is
// such a case: %i is 1 only if the else edge is never taken, and the else
// edge is never taken only if %i is 1. Taken separately, each waits for
// the other forever; solved together, the optimistic assumption is
// confirmed.
//
// 6. WHY NOT THE DATAFLOW FRAMEWORK?
// ----------------------------------
// It is a dataflow problem, forward and "must"-like, but not a gen/kill
// one (DataflowFramework.h, section 6):
//   * the facts are lattice values per SSA value, not bits;
//   * the transfer of `x = y + z` depends on the VALUES of y and z, not on
//     fixed Gen and Kill sets;
//   * it is sparse: it follows def-use edges to the instructions that can
//     change, instead of recomputing a set per block.
//
// 7. WORKED EXAMPLE
// -----------------
//   entry:  br label %loop
//   loop:   %i = phi i32 [ 1, %entry ], [ %i.next, %latch ]
//           %c = icmp eq i32 %i, 1
//           br i1 %c, label %then, label %else
//   then:   br label %latch
//   else:   br label %latch
//   latch:  %i.next = phi i32 [ %i, %then ], [ 2, %else ]
//           %again = call i1 @more()
//           br i1 %again, label %loop, label %exit
//   exit:   ret i32 %i
//
//   step  what happens
//   1     entry executable; its edge to loop is executable.
//   2     loop executable. %i = 1 (only entry's edge is executable).
//         %c = (1 == 1) = true. Only loop -> then is executable.
//   3     then executable; then -> latch executable.
//   4     latch executable. %i.next = %i from then = 1 (else's edge is
//         not executable). %again is a call: overdefined, so both latch
//         edges are executable.
//   5     loop has a new input: %i = 1 ⊓ 1 = 1. Nothing changes: done.
//
// Result: %i, %c and %i.next are 1, true and 1; else never runs.
// The transform replaces them, turns `br i1 %c` into `br label %then`, and
// deletes else:
//
//   entry:  br label %loop
//   loop:   br label %then
//   then:   br label %latch
//   latch:  %again = call i1 @more()
//           br i1 %again, label %loop, label %exit
//   exit:   ret i32 1
//
// 8. THE TRANSFORM
// ----------------
//   * Each instruction whose state is a constant: replace all its uses
//     with the constant (RAUW, as in simple constant propagation) and
//     delete it.
//   * Each br or switch whose condition is a constant: replace it by a
//     jump to the successor it selects, and remove the phi entries of the
//     dropped edges.
//   * Delete the blocks that never became executable; nothing reaches them
//     any more.
//
// 9. LIMITATIONS
// --------------
//   * undef and poison are treated as overdefined. LLVM's SCCP is cleverer
//     (an undef may be assumed to be whatever constant suits), but the
//     rules are subtle.
//   * No identities: `mul i32 %x, 0` stays, as %x is overdefined (that is
//     instsimplify's job).
//   * Memory is not tracked: loads are overdefined.
//   * select needs all three operands constant, even when its condition
//     alone decides which one it returns.
//   * No ranges: LLVM's SCCP also tracks value ranges (e.g. %x is in
//     [0, 10)), a richer lattice.
//   * One function at a time; ipsccp follows constants across calls.
//
// References:
//   * M. Wegman, F. Zadeck. Constant Propagation with Conditional Branches.
//     TOPLAS 13(2), 1991.
//   * K. Cooper, L. Torczon. Engineering a Compiler, 2nd ed. (sparse
//     simple constant propagation, and SCCP among the combined
//     optimizations).
//   * llvm/lib/Transforms/Scalar/SCCP.cpp and
//     llvm/lib/Transforms/Utils/SCCPSolver.cpp.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_SPARSE_TRANSFORMS_SCCP_H
#define COMPALGO_SPARSE_TRANSFORMS_SCCP_H

#include "llvm/IR/PassManager.h"

namespace llvm {
class Function;
} // namespace llvm

namespace compalgo {

/// Finds constants and never-taken branches together, then folds them
/// (sections 4 and 8): `opt -passes=sparse-cond-const-prop`. (Not `sccp`:
/// that name is LLVM's own SCCP, which opt finds before any plugin pass.)
class SCCPPass : public llvm::OptionalPassInfoMixin<SCCPPass> {
public:
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_SPARSE_TRANSFORMS_SCCP_H
