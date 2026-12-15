//===- LazyCodeMotion.h - Partial redundancy elimination --------*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Partial redundancy elimination (PRE) by lazy code motion (LCM, Knoop,
// Ruthing and Steffen). Value numbering (LocalValueNumbering.h,
// DominatorValueNumbering.h) removes a computation only if it is redundant
// on EVERY path; PRE also removes it when it is redundant on SOME paths,
// by inserting copies on the others.
//
// 1. THE PROBLEM
// --------------
//            entry
//           /     \
//    x = a + b    (nothing)
//           \     /
//          y = a + b        <- redundant if we came from the left
//
// y is *partially redundant*. Insert `a + b` in the right arm, and y
// becomes fully redundant: on each path it is computed exactly once, at
// the earlier copy. The left path got faster; the right path is no slower.
//
// The goal, stated precisely: as few computations as possible on EVERY
// path (computationally optimal), never adding one to any path (safe), and
// among the placements that do that, the one with the shortest live
// ranges (lifetime optimal; section 4).
//
// 2. SAFETY: ANTICIPATION
// -----------------------
// Inserting `a / b` on a path that never computed it could trap (b == 0),
// and inserting anything there wastes time. So we insert only where the
// expression is *anticipated*: computed on every path ahead, before its
// operands change. That is layer 2's very busy expressions
// (VeryBusyExprs.h), and every insertion is checked against it.
//
// In the safety test, y is partially redundant (via x), but the path
// through %join to %exit never computes the division, so no insertion is
// safe and nothing changes. PRE gives up there; it never speculates.
//
// 3. WHERE TO INSERT: EARLIEST
// ----------------------------
// LCM places computations on EDGES (i -> j); section 6 says why. The
// earliest edges where e may be inserted:
//
//   Earliest(i,j) = AntIn(j)                    anticipated at j,
//                 & !AvailOut(i)                not already computed,
//                 & (Kill(i) | !AntOut(i))      and not earlier: i changes
//                                               an operand, or e is not
//                                               anticipated at i's end
//
// For the entry block there is a virtual edge into it, with Earliest =
// AntIn(entry). Inserting at the earliest edges ("busy code motion") is
// already computationally optimal, but it computes values as early as
// possible, and they then occupy registers all the way to their uses.
//
// 4. PUSHING IT DOWN: LATER
// -------------------------
// So LCM delays each insertion as far down as it can go without losing any
// redundancy. A forward "must" problem:
//
//   LaterIn(j)  = AND over preds i of Later(i,j)      (LaterIn(entry) =
//                                                      Earliest(entry))
//   Later(i,j)  = Earliest(i,j) | (LaterIn(i) & !UEExpr(i))
//
// UEExpr(i): e is computed in i before any operand is (re)defined there
// ("upward exposed"). An insertion can slide through i only if i does not
// itself compute e: there the original computation can serve instead.
//
// This is a problem for the layer 2 framework (DataflowFramework.h) as it
// is: forward, intersection, Kill(i) = UEExpr(i), nothing generated in
// blocks, and Earliest as facts generated on edges (EdgeGen).
//
// Then:
//   Insert(i,j) = Later(i,j) & !LaterIn(j)  -- the delay stops on this edge
//   Delete(k)   = UEExpr(k) & !LaterIn(k)   -- k's computation is redundant
//
// If LaterIn(k) and UEExpr(k), the delay reached k's own computation, which
// stays: it is the one the paths through k use.
//
// 5. ON SSA: TEMPORARIES, THEN SSA CONSTRUCTION
// ---------------------------------------------
// In the textbook, every copy of e assigns one temporary variable t, and a
// deleted computation reads t. On SSA, two copies meeting at a join need a
// phi to merge them. Instead of placing phis by hand, this pass reuses
// layer 0:
//
//   * each expression that moves gets a temporary alloca, t;
//   * every inserted copy, and every computation that stays, stores to t;
//   * every deleted computation becomes a load of t;
//   * then SSA construction (SSAConstruction.h) promotes t, placing the
//     phis by dominance frontiers.
//
// The worked diamond of section 1, before promotion and after it:
//
//   left:  %x = add %a, %b             left:  %x = add %a, %b
//          store %x, ptr %t
//   right: %c = add %a, %b             right: %c = add %a, %b
//          store %c, ptr %t
//   join:  %y = load ptr %t            join:  %y = phi [%x, %left],
//                                                      [%c, %right]
//
// SSA construction promotes EVERY promotable alloca, so it will also
// promote any the input still has; in practice the input is already SSA.
//
// Two more SSA facts:
//   * An operand has one definition, which dominates its uses. So Kill(i)
//     means "i defines an operand (maybe as a phi)", and anticipation
//     stops there; that is why an insertion point always sees the operands
//     defined.
//   * Copies of one expression may carry different poison flags (nsw,
//     exact, ...). As in LocalValueNumbering.h section 4, all of them,
//     inserted or kept, get only the flags every computation had.
//
// A second computation of e in the same block as the first is *locally*
// redundant; it reads t too.
//
// 6. CRITICAL EDGES
// -----------------
// An insertion on edge i -> j goes at the end of i if j is i's only
// successor, or at the start of j if i is j's only predecessor. Otherwise
// the edge is *critical*: code at the end of i would also run on i's other
// edges, and code at the start of j on j's other edges. Neither is safe, so
// the edge is split: a new block on it holds the copy.
//
// 7. LOOPS, AND LICM
// ------------------
// PRE also hoists loop invariants, when it may. In a do-while loop, the
// body runs at least once, so an invariant `a * b` is anticipated before
// the loop, and the copy around the back edge is partially redundant: it
// moves to the preheader. In a while loop the test comes first; on the
// path that exits at once, `a * b` is never computed, so it is not
// anticipated before the loop, and PRE, being safe, leaves it in the body.
// Hoisting it anyway (speculation, when it cannot trap) is what LICM
// does, in layer 5.
//
// 8. WHAT LLVM DOES
// -----------------
// LLVM's GVN does PRE one instruction at a time, inserting into one
// predecessor (as in section 1) and building phis directly; it also
// does load PRE. GVNHoist and GVNSink move code between siblings. Few
// production compilers run LCM as written, but its equations are a classic
// interview topic, and GCC's RTL PRE implements them.
//
// 9. LIMITATIONS
// --------------
//   * Lexical: expressions match by opcode and operand names, as in layer
//     2. Run value numbering first so equal values have equal names.
//   * Loads are left alone: memory makes anticipation and availability
//     depend on every store.
//   * Two edges from one block to the same successor (a switch) are one
//     edge here.
//
// References:
//   * J. Knoop, O. Ruthing, B. Steffen. Lazy Code Motion. PLDI 1992.
//   * E. Morel, C. Renvoise. Global Optimization by Suppression of Partial
//     Redundancies. CACM 22(2), 1979. (The original PRE.)
//   * K. Drechsler, M. Stadel. A Variation of Knoop, Ruthing, and Steffen's
//     Lazy Code Motion. SIGPLAN Notices 28(5), 1993. (The edge form.)
//   * K. Cooper, L. Torczon. Engineering a Compiler, 2nd ed., chapter
//     10.3.1.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_REDUNDANCY_TRANSFORMS_LAZYCODEMOTION_H
#define COMPALGO_REDUNDANCY_TRANSFORMS_LAZYCODEMOTION_H

#include "llvm/IR/PassManager.h"

namespace llvm {
class Function;
} // namespace llvm

namespace compalgo {

/// Partial redundancy elimination (section 4):
/// `opt -passes=lazy-code-motion`.
class LazyCodeMotionPass
    : public llvm::OptionalPassInfoMixin<LazyCodeMotionPass> {
public:
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_REDUNDANCY_TRANSFORMS_LAZYCODEMOTION_H
