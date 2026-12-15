//===- Reassociation.h - Rank-based reassociation ---------------*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Rewrite chains of one associative, commutative operator into a
// canonical order, so that equal sums look equal and invariant parts come
// first:
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes=reassociate-by-rank \
//         -S test.ll
//
// 1. WHAT VALUE NUMBERING MISSES
// ------------------------------
// Value numbering (ValueNumbering.h) knows a + b = b + a: it sorts the
// operands of commutative operators. It does not know (a + b) + c =
// a + (b + c): the two have different operands at every level. Neither
// does LICM see that in (i + a) + b, inside a loop over i, the part a + b
// is invariant: the tree groups i with a.
//
// 2. EXPRESSION TREES
// -------------------
// For add, mul, and, or and xor on integers, the order of evaluation does
// not matter: a tree of one such operator is just its list of *leaves*.
//
//   %t1 = add %c, %a           leaves of %t3: %c, %a, 7, %b, 3
//   %t2 = add %t1, 7           (interior nodes: same operator, used once,
//   %t3 = add %t2, %b           in the same block; anything else is a leaf)
//   ...  = add %t3, 3
//
// Rewrite it as a chain in a canonical order, constants folded into one
// at the end: ((%a + %b) + %c) + 10. Two trees with the same leaves now
// give the same chain, and value numbering finds the shared prefixes.
//
// 3. RANKS (BRIGGS AND COOPER)
// ----------------------------
// The order is by *rank*, how late a value is known:
//   * constants: 0 (they are folded anyway);
//   * arguments: 1, 2, ...;
//   * a phi, load, call (anything value numbering cannot compute): the
//     rank of its block, its position in reverse postorder (times 2^16);
//   * any other instruction: the highest rank of its operands.
// Low ranks go first, innermost. A loop-invariant value has a lower rank
// than one that changes in the loop (the loop header's phis rank like the
// header, which comes after the preheader), so invariant leaves end up
// together at the start of the chain: (a + b) + i, and LICM hoists a + b.
// Ties are broken by position, so the order is deterministic.
//
// 4. WHAT CAN GO WRONG
// --------------------
//   * Overflow flags. `add nsw` promises no signed overflow for *this*
//     order of additions. At x = INT_MAX, (x + -1) + 1 never overflows,
//     but the reordered (x + 1) + -1 does in between: with nsw kept, that
//     would be poison. So the new chain carries no nsw or nuw.
//   * Floating point. fadd is not associative: (1e30 + -1e30) + 1 = 1,
//     1e30 + (-1e30 + 1) = 0. Only with fast-math (`reassoc`) may a
//     compiler do this; this pass leaves floating point alone.
//   * Code growth. A value used twice inside a tree is a leaf, not an
//     interior node: it is computed once and kept.
//
// 5. LIMITATIONS
// --------------
//   * Subtraction is not turned into the addition of a negation (LLVM
//     does, to reassociate through it).
//   * No cancellation (x + -x, x ^ x) or factoring (a*b + a*c); LLVM's
//     Reassociate does both.
//   * Trees stop at block boundaries.
//
// References:
//   * P. Briggs, K. Cooper. Effective Partial Redundancy Elimination.
//     PLDI 1994 (ranks and reassociation for PRE).
//   * K. Cooper, L. Torczon. Engineering a Compiler, section 10.3.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_REDUNDANCY_TRANSFORMS_REASSOCIATION_H
#define COMPALGO_REDUNDANCY_TRANSFORMS_REASSOCIATION_H

#include "llvm/IR/PassManager.h"

namespace compalgo {

class ReassociationPass
    : public llvm::OptionalPassInfoMixin<ReassociationPass> {
public:
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_REDUNDANCY_TRANSFORMS_REASSOCIATION_H
