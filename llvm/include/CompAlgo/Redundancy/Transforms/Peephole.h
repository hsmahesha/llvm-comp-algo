//===- Peephole.h - Algebraic simplification on a worklist ------*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Rewrite instructions by small algebraic rules until none applies: LLVM's
// InstCombine in miniature.
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes=peephole -S test.ll
//
// 1. PEEPHOLE OPTIMIZATION
// ------------------------
// Originally (McKeeman, 1965) a window of a few instructions slid over
// assembly, replacing patterns by cheaper ones. On SSA the "window" is an
// instruction and the instructions defining its operands, however far
// apart: the def-use chains bring them together. The rules here:
//
//   identities        x + 0, x - 0, x * 1, x / 1, x | 0, x ^ 0, x & -1,
//                     x << 0, x >> 0                         => x
//   annihilators      x * 0, x & 0                           => 0
//   self              x - x, x ^ x  => 0;   x & x, x | x     => x
//                     icmp eq x, x  => true (and the like)
//   double negation   0 - (0 - x)                            => x
//   constants         all operands constant                  => folded
//                     (x op c1) op c2, op associative        => x op (c1 op c2)
//   strength          x * 2^k => x << k;  udiv x, 2^k => lshr x, k;
//                     urem x, 2^k => and x, 2^k - 1
//   select            select true, a, b => a;  select c, a, a => a
//
// 2. CANONICAL FORMS
// ------------------
// Rules match fewer shapes when code has a canonical form:
//   * a constant operand of a commutative operator goes on the right
//     (1 + x becomes x + 1), so rules only look at the right;
//   * x - c becomes x + (-c), so additions of constants all look alike.
// Other passes rely on the same forms: value numbering sees x + 1 and
// 1 + x as one expression either way, but simpler rules here.
//
// 3. WHY NOT sdiv x, 2^k => ashr x, k?
// ------------------------------------
// They differ for negative x: sdiv rounds toward zero, ashr toward minus
// infinity (-7 / 2 = -3, -7 >> 1 = -4). Compilers emit ashr plus a fix-up
// that adds 2^k - 1 to negative x first. A favourite interview question;
// this pass only rewrites the unsigned forms.
//
// 4. THE WORKLIST
// ---------------
// Every instruction starts on the worklist. When one is rewritten, its
// users go back on (they may now match a rule), and so does the new
// instruction. Dead instructions are deleted as they appear. Each rule
// makes the code smaller or moves it toward the canonical form, so it
// ends. The rules are written with LLVM's PatternMatch, as InstCombine's
// thousands of rules are:
//
//   match(I, m_Mul(m_Value(X), m_Power2(C)))     x * 2^k, binding X and C
//
// 5. FLAGS
// --------
// A rewrite must not promise more than the original: `mul nsw x, 4`
// becomes `shl x, 2` without nsw (shl nsw means something else), and
// x + (c1 + c2) gets no flags, since folding the constants can change
// where an overflow would happen.
//
// References:
//   * W. McKeeman. Peephole Optimization. CACM, 1965.
//   * LLVM's InstCombine (llvm/lib/Transforms/InstCombine).
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_REDUNDANCY_TRANSFORMS_PEEPHOLE_H
#define COMPALGO_REDUNDANCY_TRANSFORMS_PEEPHOLE_H

#include "llvm/IR/PassManager.h"

namespace compalgo {

class PeepholePass : public llvm::OptionalPassInfoMixin<PeepholePass> {
public:
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_REDUNDANCY_TRANSFORMS_PEEPHOLE_H
