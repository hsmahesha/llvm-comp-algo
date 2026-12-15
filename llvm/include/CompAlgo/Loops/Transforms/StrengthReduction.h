//===- StrengthReduction.h - Strength reduction and LFTR --------*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Strength reduction: replace a multiplication by an induction variable
// with an addition carried around the loop. Then linear function test
// replacement (LFTR): move the exit test onto the new variable, so the old
// one can die. The last lesson of layer 5, built on the mini-SCEV of
// InductionVariables.h, as LLVM's loop-reduce and IndVarSimplify are built
// on ScalarEvolution.
//
// 1. THE IDEA
// -----------
//   for (i = 0; i != 100; i++)        for (i = 0, t = 0; i != 100;
//     a[4 * i] = 0;                           i++, t += 4)
//                                       a[t] = 0;
//
// %t = mul %i, 4 is the recurrence {0,+,4}: it starts at 0 and grows by 4
// on every iteration. So keep it in a variable of its own: a new header
// phi starting at 0 in the preheader, plus 4 at the end of the latch. The
// multiplication (a "strong" operation) becomes an addition (a "weak"
// one). Historically a big win; on today's CPUs it mostly saves the
// address arithmetic in array loops.
//
// In general, every `mul` or `shl` that is a recurrence {S,+,T} with an
// induction variable as operand becomes
//
//   preheader:  S and T, computed once
//   header:     %t.sr = phi [S, %preheader], [%t.sr.next, %latch]
//   latch:      %t.sr.next = add %t.sr, T
//
// and every use of the old value uses %t.sr. Inside the loop, %t.sr holds
// S + k*T on iteration k, the old value. A use after the loop sees it from
// the last iteration, which (when the old definition dominates that use)
// also computed the old value.
//
// 2. THE EXPANDER
// ---------------
// S and T are linear expressions like `4*%a + 8` (InductionVariables.h,
// section 1); writing one out as IR (multiply, add) is *expanding* it.
// LLVM's SCEVExpander does this for any SCEV, choosing the cheapest
// instructions and reusing existing ones.
//
// 3. OVERFLOW IS FINE
// -------------------
// Integer arithmetic in LLVM wraps around modulo 2^n. Adding T k times
// gives S + k*T modulo 2^n, the very bits the multiplication computed,
// overflow or not. Only the poison flags (nsw, nuw) do not carry over: the
// old `mul nsw` promised something about the product, not about the
// running sum. The new instructions have no flags.
//
// 4. LINEAR FUNCTION TEST REPLACEMENT
// -----------------------------------
// After the multiplications are gone, %i may be used only by its own
// increment and by the exit test `%i == 100`. Rewrite the test to use the
// new variable, and %i's phi and increment form a dead cycle: delete it.
// With BTC the backedge-taken count (InductionVariables.h, section 4), the
// loop leaves on iteration BTC, where the new variable R is
//
//   R.Start + BTC * R.Step        (here 0 + 100 * 4 = 400)
//
// so the new test is `%t.sr == 400` (or `!=`, to match the branch).
//
// 5. WHEN LFTR IS SAFE
// --------------------
// The new test must not fire EARLY: R must not reach its final value on an
// earlier iteration by wrapping around. With R = 4*i on i32 and a symbolic
// trip count n, iterations k and k + 2^30 give the same 4*k: if n >= 2^30,
// the new test would leave early. LFTR here requires a proof:
//
//   * R's step is odd. Multiplying by an odd number is a one-to-one map
//     modulo 2^n, so R(k) == R(BTC) only for k == BTC (k <= BTC < 2^n);
//   * or BTC is a constant and |BTC * Step| < 2^(n-1): no wrap at all.
//
// So `a[4*i]` with `i != n` keeps %i. LLVM proves more, from SCEV's wrap
// flags (e.g. an `nuw` increment, or the type of the trip count). LFTR is
// also skipped if %i has other uses: then nothing dies, nothing is gained.
//
// 6. WHAT IS NOT DONE
// -------------------
//   * Multiplication by a symbolic invariant, `i * %c`: the mini-SCEV
//     cannot express c * {S,+,T} (InductionVariables.h, section 3).
//     Operator strength reduction (Cooper, Simpson and Vick) handles it,
//     computing the new step `c*T` in the preheader.
//   * Sharing: `4*i` and `8*i` get one new variable each. LLVM's
//     loop-reduce chooses among IV forms with a cost model (registers,
//     addressing modes), which is most of its complexity.
//
// 7. WHAT IS CHECKED
// ------------------
// In builds with assertions enabled, after the transform: every new phi
// must be, according to LLVM's ScalarEvolution, the recurrence of the
// instruction it replaced; a constant backedge-taken count must not change
// under LFTR; and the IR must verify.
//
// References:
//   * F. Allen, J. Cocke, K. Kennedy. Reduction of Operator Strength. In
//     Program Flow Analysis, Prentice Hall, 1981.
//   * K. Cooper, L. T. Simpson, C. Vick. Operator Strength Reduction. ACM
//     TOPLAS 23(5), 2001.
//   * K. Cooper, L. Torczon. Engineering a Compiler, 2nd ed., chapter
//     10.7.2.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_LOOPS_TRANSFORMS_STRENGTHREDUCTION_H
#define COMPALGO_LOOPS_TRANSFORMS_STRENGTHREDUCTION_H

#include "llvm/IR/PassManager.h"

namespace llvm {
class Function;
} // namespace llvm

namespace compalgo {

/// Strength reduction and LFTR (sections 1 and 4):
/// `opt -passes=strength-reduction`.
class StrengthReductionPass
    : public llvm::OptionalPassInfoMixin<StrengthReductionPass> {
public:
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_LOOPS_TRANSFORMS_STRENGTHREDUCTION_H
