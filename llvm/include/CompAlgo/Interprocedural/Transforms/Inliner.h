//===- Inliner.h - Function inlining ----------------------------*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Inlining: replace a call with a copy of the called function's body. The
// lesson of layer 6 (interprocedural). Every pass so far looked inside one
// function; inlining is how most of them get to see across a call.
//
// 1. WHY INLINE
// -------------
// The call itself is cheap on modern machines; saving it is the small win.
// The big one is what the copy ENABLES. Inside the caller, the callee's
// body sees the actual arguments:
//
//   int sq(int x) { return x * x; }       f():  return sq(3) + 1;
//
// After inlining, `3 * 3 + 1` is folded by constant propagation (layer 3);
// a callee's loop may become loop invariant in the caller (layer 5); a
// value computed in both may be redundant (layer 4). The test file shows
// sparse-cond-const-prop folding an inlined body to a constant.
//
// The cost is code size: each inlined call site adds a copy of the body.
//
// 2. THE MECHANICS
// ----------------
// For `%r = call i32 @g(i32 %a, i32 %b)` in block B of the caller:
//
//   a. Split B right after the call. The second half, the *continuation*,
//      is where the call returns to.
//   b. Clone every block of @g into the caller. Map each parameter of @g
//      to the call's argument (%x -> %a, %y -> %b), and each block and
//      instruction of @g to its clone; then *remap* the clones, so that
//      they use the arguments and each other, not @g's originals.
//   c. End B with a branch to the cloned entry block, instead of the call.
//   d. Turn every cloned `ret i32 %v` into `br %continuation`. With
//      several returns, a phi at the top of the continuation picks the
//      returned value by where control came from; with one, it is just
//      that value.
//   e. Replace %r by the phi (or the value), and erase the call.
//   f. Move @g's allocas (its local variables) from the cloned entry
//      block to the caller's entry block. Left where they were, they are
//      no longer in the entry block: an alloca there runs each time
//      control passes, so a call inlined into a loop would allocate a new
//      stack slot on every iteration and grow the stack without bound.
//      In the entry block they are static: allocated once, with the frame.
//
// LLVM's InlineFunction does this, and much more (section 6). This pass
// writes the steps out, and uses only LLVM's cloning helpers
// (CloneBasicBlock, RemapInstruction).
//
// 3. WHICH CALLS: THE POLICY
// --------------------------
// A call is inlined if it calls, directly, a function with a body that is
// not variadic and not marked noinline, outside the caller's own recursion
// group (section 4), and
//
//   * the callee is marked alwaysinline, or
//   * the callee is small: at most a threshold of instructions, 20 by
//     default; `-passes='simple-inline<threshold=8>'` sets it, or
//   * the callee has internal linkage and this is its only call: after
//     inlining, nothing else can call it, so it is deleted, and the
//     program does not grow at all.
//
// The threshold is a heuristic; there is no right number. LLVM's cost
// model estimates the size AFTER simplification: a constant argument that
// makes a branch fold away makes the callee "cheaper" at that call site.
//
// 4. ORDER: BOTTOM-UP, AND RECURSION
// ----------------------------------
// The *call graph* has an edge from each function to each function it
// calls directly. Its strongly connected components (layer 0's SCC.h, a
// third use after the CFG and the SSA graph of InductionVariables.h) are
// the recursion groups: a function that calls itself, or functions that
// call each other.
//
//   * A call within a group is never inlined: inlining a recursive call
//     makes another recursive call appear, forever.
//   * Tarjan's algorithm finds SCCs sinks first, i.e. callees before
//     callers: *bottom-up* order. So when a caller is visited, its callees
//     have already absorbed their own small callees, and their size, and
//     the decision, is up to date. This is the order of LLVM's inliner
//     and of most interprocedural passes (the CGSCC pass manager).
//
// Calls that appear in a caller by inlining are not considered again in
// the same run: they were the callee's calls, which the callee kept.
//
// 5. WHAT IS CHECKED
// ------------------
// In builds with assertions enabled: no cloned instruction may still refer
// to the callee (a value or block that remapping missed), and the module
// must verify.
//
// 6. LIMITATIONS, AND WHAT LLVM ADDS
// ----------------------------------
//   * Only `call`, not `invoke`: inlining into exception handling needs
//     the callee's calls turned into invokes to the caller's handler.
//   * No `byval` or similar arguments, which need a copy of the memory.
//   * No debug info: LLVM gives every inlined instruction an `inlinedAt`
//     location, so a debugger can show the call stack.
//   * Indirect calls are never inlined; LLVM first tries to turn them
//     into direct calls (devirtualization, or after constant propagation).
//   * Attributes of the call and the callee (nonnull, noalias, ...) are
//     dropped; LLVM turns many of them into facts in the caller.
//
// References:
//   * K. Cooper, L. Torczon. Engineering a Compiler, 2nd ed., chapter
//     8.7.1 (inline substitution).
//   * LLVM, lib/Transforms/Utils/InlineFunction.cpp and
//     lib/Analysis/InlineCost.cpp.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_INTERPROCEDURAL_TRANSFORMS_INLINER_H
#define COMPALGO_INTERPROCEDURAL_TRANSFORMS_INLINER_H

#include "llvm/IR/PassManager.h"

namespace llvm {
class Module;
} // namespace llvm

namespace compalgo {

/// Inlines small and single-use functions, bottom-up (sections 3 and 4):
/// `opt -passes=simple-inline`.
class SimpleInlinerPass
    : public llvm::OptionalPassInfoMixin<SimpleInlinerPass> {
public:
  explicit SimpleInlinerPass(unsigned Threshold = 20) : Threshold(Threshold) {}
  llvm::PreservedAnalyses run(llvm::Module &M,
                              llvm::ModuleAnalysisManager &MAM);

private:
  unsigned Threshold; // Section 3: the largest callee, in instructions.
};

} // namespace compalgo

#endif // COMPALGO_INTERPROCEDURAL_TRANSFORMS_INLINER_H
