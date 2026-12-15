//===- LocalValueNumbering.h - Value numbering in one block -----*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Local value numbering (LVN): find instructions in a basic block that
// compute a value already computed earlier in the block, and reuse it. The
// first lesson of layer 4 (redundancy elimination), and the building block
// of dominator-based value numbering (next).
//
// 1. THE IDEA
// -----------
// Give every value a *value number* (VN), so that two values with the same
// number are known to be equal. Walk the block from top to bottom with a
// hash table from expressions to numbers:
//
//   for each instruction I:  x = op a, b
//     key = (op, VN(a), VN(b))
//     if key is in the table:  I recomputes a known value: replace I by
//                              the *leader* of that number (the value that
//                              first had it) and delete I
//     else:                    VN(x) = a new number; table[key] = VN(x);
//                              x is the leader of VN(x)
//
// A value seen for the first time (an argument, a constant, a value from
// another block, a call) gets a new number. The same constant is always
// the same value, so it always has the same number.
//
// 2. WHAT IT ADDS OVER AVAILABLE EXPRESSIONS
// ------------------------------------------
// Layer 2's available expressions (AvailableExprs.h) already finds an
// `add %a, %b` computed twice. On SSA, LVN's gain is that it compares
// VALUE NUMBERS, not operand names:
//
//   a. Commutativity. Before building the key, the operand numbers of a
//      commutative operation (add, mul, and, or, xor, icmp eq, ...) are
//      sorted, so `add %b, %a` matches `add %a, %b`. A compare is put in
//      order by swapping its operands and its predicate: `icmp sgt %b, %a`
//      is `icmp slt %a, %b`.
//   b. Chains. Once %t2 is known equal to %t1, `mul %t2, %c` has the same
//      key as `mul %t1, %c`. Available expressions sees different
//      operand names and stops.
//   c. Folding and identities. If the operands are constants, the result
//      is folded (as in simple constant propagation). A few integer
//      identities are applied by hand:
//        x + 0, x - 0, x * 1, x | 0, x ^ 0, x & x, x | x   ->  x
//        x * 0, x & 0, x - x, x ^ x                         ->  0
//      "x - x" means two operands with the same value number, not just the
//      same name: %t1 - %t2 is 0 if %t1 and %t2 got the same number.
//
// 3. LOADS: MEMORY IN ONE BLOCK
// -----------------------------
// A load is numbered by its pointer and type: (VN(p), type) -> VN of the
// value in memory.
//   * A second load of the same pointer and type reuses the first one.
//   * `store v, ptr p` records that memory at p holds v, so a later
//     `load p` is replaced by v: *store-to-load forwarding*.
//   * Anything that may write memory (a store, a call, a volatile or
//     atomic access) makes the table forget ALL loads, before a store
//     records its own value. Without alias analysis, any pointer may point
//     where the write went.
//
// 4. POISON FLAGS
// ---------------
// `add nsw %a, %b` is poison if the addition overflows; plain `add %a, %b`
// just wraps. They compute the same bits whenever both are defined, so
// they get the same number. But if the nsw one is the leader and replaces
// the plain one, the plain one's users now see poison where they did not
// before: a miscompile. So when an instruction is replaced, the leader
// keeps only the flags BOTH had (Instruction::andIRFlags), here dropping
// nsw. LLVM's GVN and EarlyCSE do exactly this; it is a favourite
// interview question.
//
// 5. FLOATING POINT
// -----------------
// The identities of section 2c are for integers only. For floats,
// `x + 0.0` is not x when x is -0.0 (the result is +0.0), and `x - x` is
// not 0.0 when x is NaN or infinity. Folding all-constant operands is
// still fine: the folder knows the rules.
//
// 6. WORKED EXAMPLE
// -----------------
//                                  key              VN    action
//   %t1 = add i32 %a, %b           add v0 v1        v2    a=v0, b=v1; new
//   %t2 = add i32 %b, %a           add v0 v1        v2    sorted: = %t1
//   %u1 = mul i32 %t1, %c          mul v2 v3        v4    c=v3; new
//   %u2 = mul i32 %t2, %c          mul v2 v3        v4    chain: = %u1
//   %z  = sub i32 %u1, %u2         sub v4 v4        v5    x - x: = 0
//   %r  = add i32 %z, %a           add v5 v0        v0    x + 0: = %a
//   ret i32 %r                                            ret i32 %a
//
// Result:
//
//   %t1 = add i32 %a, %b
//   %u1 = mul i32 %t1, %c
//   ret i32 %a
//
// %t1 and %u1 are now unused. Deleting them is dead code elimination's
// job (SimpleDCE.h); LVN only replaces redundant computations.
//
// 7. WHAT LLVM DOES
// -----------------
// EarlyCSE is LLVM's fast value numbering: it does this, but over the
// dominator tree (like the next lesson) and with more memory reasoning.
// InstSimplify holds the full list of identities. GVN and NewGVN are the
// heavier global versions.
//
// 8. LIMITATIONS
// --------------
//   * One block at a time: the table starts empty in every block, so a
//     computation in a dominating block is not seen. Dominator-based
//     value numbering (next) fixes this.
//   * Phis, calls, allocas, selects and GEPs always get a new number; two
//     identical phis are left for the next lesson.
//   * No alias analysis: every write forgets every load.
//   * Dead code is left behind (section 6).
//
// References:
//   * J. Cocke, J. Schwartz. Programming Languages and Their Compilers.
//     Courant Institute, 1970. (The original value numbering.)
//   * K. Cooper, L. Torczon. Engineering a Compiler, 2nd ed., chapter
//     8.4.1 (local value numbering).
//   * P. Briggs, K. Cooper, L. Simpson. Value Numbering. Software: Practice
//     and Experience 27(6), 1997.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_REDUNDANCY_TRANSFORMS_LOCALVALUENUMBERING_H
#define COMPALGO_REDUNDANCY_TRANSFORMS_LOCALVALUENUMBERING_H

#include "llvm/IR/PassManager.h"

namespace llvm {
class Function;
} // namespace llvm

namespace compalgo {

/// Replaces redundant computations block by block (section 1):
/// `opt -passes=local-value-numbering`.
class LocalValueNumberingPass
    : public llvm::OptionalPassInfoMixin<LocalValueNumberingPass> {
public:
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_REDUNDANCY_TRANSFORMS_LOCALVALUENUMBERING_H
