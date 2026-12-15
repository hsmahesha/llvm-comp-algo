//===- SSAConstruction.h - SSA construction (mem2reg) -----------*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// SSA construction: turning variables kept in memory into SSA values with
// phi nodes, as in Cytron et al.'s classic algorithm. On LLVM IR this is
// what the mem2reg pass does; this is our own version of it.
//
// This lesson builds on the dominator tree (DomTree.h) and dominance
// frontiers (DominanceFrontierCytron.h). It is the first transform in this
// repository: it rewrites the IR instead of printing a result.
//
// 1. WHAT IS SSA?
// ---------------
// In Static Single Assignment (SSA) form, every variable is assigned exactly
// once in the program text. A variable that the source assigns several
// times becomes several SSA values, one per assignment:
//
//   x = a;            x1 = a;
//   x = x + 1;   ->   x2 = x1 + 1;
//   use(x);           use(x2);
//
// Where control flow merges, a variable can arrive with different values
// along different paths. SSA merges them with a *phi node*:
//
//   if (c) x = a;            then: x1 = a
//   else   x = b;      ->    else: x2 = b
//   use(x);                  join: x3 = phi [x1, then], [x2, else]
//                                  use(x3)
//
// A phi picks the incoming value that belongs to the edge control flow
// actually came from. It has one operand per predecessor edge, and it acts
// as if that operand were copied at the end of that predecessor.
//
// Why compilers want SSA:
//   * Every use has exactly one definition, so def-use chains are explicit
//     and cheap: an SSA value *is* its definition.
//   * Every definition dominates its uses (a phi operand counts as used at
//     the end of its predecessor). LLVM's IR verifier checks this.
//   * Many optimizations (constant propagation, GVN, dead code elimination,
//     ...) become simpler and faster on SSA, because they no longer have to
//     track which assignment of a variable reaches which use.
//
// LLVM IR is always in SSA form for its registers. But clang, at -O0, keeps
// every local variable in memory: an `alloca` slot, read with `load` and
// written with `store`. Memory is not SSA, so no phis are needed. The
// mem2reg pass then promotes those slots to SSA values: this lesson.
//
// 2. WHICH VARIABLES CAN BE PROMOTED?
// -----------------------------------
// An alloca can be promoted when it behaves like a plain variable: it is in
// the entry block, holds a single value (not an array), and is used only by
// non-volatile loads and stores of exactly its type, with its address never
// stored, passed to a call, or used in pointer arithmetic. If the address
// escapes, the slot can be read or written behind our back, and it must
// stay in memory.
//
// For each promotable alloca (a "variable" from here on) the algorithm
// makes two steps: place phi nodes, then rename.
//
// 3. STEP 1: WHERE PHI NODES GO
// -----------------------------
// A store to variable v in block X is a definition of v. Recall (part 1 of
// the dominance frontier lesson) that DF(X) is exactly where X's
// definitions meet definitions from paths that avoid X. So:
//
//   every block in DF(X), for every block X that stores to v, needs a phi
//   for v.
//
// But a phi is itself a new definition of v, in its own block, so its
// block's frontier needs phis too. Repeating this until nothing is added
// gives the *iterated dominance frontier* DF+ of the defining blocks:
//
//   Worklist = blocks that store to v
//   while Worklist is not empty:
//     take a block X from the Worklist
//     for each Y in DF(X):
//       if Y has no phi for v yet:
//         put a phi for v in Y
//         if Y was never on the Worklist: add Y to the Worklist
//
// Each block enters the worklist at most once per variable, so this is
// fast.
//
// 4. MINIMAL, SEMI-PRUNED AND PRUNED SSA
// --------------------------------------
// The phis of step 3 give *minimal* SSA: the fewest phis such that every
// use sees exactly one reaching definition. But some of those phis are
// dead: they merge values of a variable that is never read afterwards.
// Example: a temporary t assigned and used in both branches of an if,
// never used after the join, still gets a phi in the join block.
//
//   * Pruned SSA: put a phi in Y only if v is *live* at the start of Y,
//     i.e. some path from Y's start reads v before writing it. This is
//     what LLVM's mem2reg builds. It needs a small liveness computation:
//
//       LiveIn = blocks that read v before any write to v in the block
//       repeat: for each block B in LiveIn, for each predecessor P of B:
//                 if P does not write v: add P to LiveIn
//
//     (A block that writes v before reading it is not live-in: whatever
//     value v had when entering it is overwritten.) The phi placement of
//     step 3 then skips every Y not in LiveIn; such a Y gets no phi and is
//     not a new definition either.
//
//   * Semi-pruned SSA is a cheap middle ground: skip variables that are
//     only used in the block where they are defined, without full
//     liveness.
//
// This file provides two passes: `ssa-construction` builds pruned SSA,
// `ssa-construction-minimal` builds minimal SSA, so their outputs can be
// compared side by side (see the tests).
//
// 5. STEP 2: RENAMING
// -------------------
// Now every load of v must be replaced by the SSA value that reaches it,
// every store of v becomes "v now has this value", and every phi needs one
// operand per predecessor edge. The key fact: the value of v reaching a
// point is the one from the *nearest* definition above it in the dominator
// tree (a store earlier in the same block, a phi, or a store in a
// dominating block). Definitions in non-dominating blocks cannot reach it
// without passing a phi, and step 3 put a phi there.
//
// So walk the dominator tree from the root, keeping for each variable a
// *stack* of values; the top of v's stack is v's current value:
//
//   initially the stack of every v holds `undef` (read before any write)
//
//   Enter(B):
//     for each phi for v in B:      push the phi onto v's stack
//     for each instruction in B, in order:
//       load of v:   replace it by top(v), delete it
//       store to v:  push the stored value onto v's stack, delete it
//     for each CFG successor S of B:
//       for each phi for v in S:    add operand (top(v), from B)
//     then enter B's children in the dominator tree
//   Leave(B):
//     pop everything B pushed, restoring the values B's dominator had
//
// The pops are what make the stacks right: when the walk moves on to B's
// sibling, the definitions made in B (which do not dominate the sibling)
// are gone again.
//
// Two details LLVM's verifier insists on:
//   * A phi needs one operand per predecessor *edge*: a switch jumping to
//     S twice from B adds two operands from B.
//   * Predecessors unreachable from the entry are never visited by the
//     walk, but still need an operand: they get `poison`. Loads in
//     unreachable blocks are replaced by `poison` and their stores deleted.
//
// Finally the allocas, now unused, are deleted.
//
// In the code: findPromotableAllocas(), computeLiveInBlocks(),
// placePhis(), and rename() with its Enter/Leave helpers.
//
// 6. WORKED EXAMPLE
// -----------------
// int sum(int n) { int s = 0; for (int i = 0; i < n; ++i) s += i;
//                  return s; }
//
// At -O0 (simplified; s and i are allocas):
//
//   entry:  store 0 -> s; store 0 -> i; br header
//   header: %i1 = load i; %c = icmp slt %i1, %n; br %c, body, exit
//   body:   %s1 = load s; %i2 = load i; %add = add %s1, %i2
//           store %add -> s
//           %i3 = load i; %inc = add %i3, 1; store %inc -> i; br header
//   exit:   %s2 = load s; ret %s2
//
// Step 1. s and i are both written in entry and body. DF(entry) = {},
// DF(body) = {header}; then DF(header) = {header}, already done. Both s
// and i are live at the start of header (exit reads s, header reads i), so
// pruned and minimal agree: header gets %s.0 and %i.0.
//
// Step 2. Dominator tree: entry -> header -> {exit, body}.
//
//   Enter entry:  s: [undef, 0]   i: [undef, 0]
//                 header's phis get (0, entry), (0, entry)
//   Enter header: s: [.., %s.0]   i: [.., %i.0]
//                 %i1 := %i.0
//   Enter exit:   %s2 := %s.0                    Leave exit (no pops)
//   Enter body:   %s1 := %s.0, %i2 := %i.0, push %add onto s
//                 %i3 := %i.0, push %inc onto i
//                 header's phis get (%add, body), (%inc, body)
//   Leave body:   pop %add, %inc
//
// Result:
//
//   entry:  br header
//   header: %s.0 = phi [0, entry], [%add, body]
//           %i.0 = phi [0, entry], [%inc, body]
//           %c = icmp slt %i.0, %n; br %c, body, exit
//   body:   %add = add %s.0, %i.0; %inc = add %i.0, 1; br header
//   exit:   ret %s.0
//
// 7. INTERVIEW NOTES
// ------------------
// Key facts:
//   * SSA: one static assignment per value; phis merge values at join
//     points; every definition dominates its uses.
//   * Cytron's construction: (1) place phis at DF+ of the defining blocks,
//     (2) rename by a dominator tree walk with a stack per variable.
//   * Minimal vs pruned (liveness-filtered) vs semi-pruned SSA (section 4).
//     LLVM's mem2reg builds pruned SSA.
//   * Cost: DF+ and renaming are close to linear in the program size in
//     practice; the frontiers themselves can be quadratic in rare cases.
//   * In LLVM, clang emits allocas at -O0 and mem2reg (or SROA, which also
//     splits aggregates) promotes them.
//
// Questions you may be asked:
//   * "Convert this code to SSA by hand." Find each variable's defining
//     blocks, place phis at DF+ (optionally pruned by liveness), then
//     rename along the dominator tree, as in the worked example.
//   * "Why the dominance frontier and not simply every join point?"
//     Putting a phi for every variable at every join point is correct but
//     wasteful; DF+ is exactly where different definitions can meet.
//   * "Why iterate the frontier?" A phi is a new definition (section 3).
//   * "Why rename in dominator tree order?" The reaching definition is the
//     nearest dominating one; the stacks hold exactly the definitions of
//     the blocks on the tree path to the current block (section 5).
//   * "What is a phi, semantically? Where are its operands used?" A choice
//     by incoming edge; each operand is used at the end of its predecessor
//     (that is how dominance is checked for phis).
//   * "What happens to a variable read before it is written?" It gets
//     undef: the initial bottom of every stack.
//   * "How do you leave SSA?" Replace each phi by copies at the ends of its
//     predecessors; care is needed with critical edges and with phis that
//     read each other's values (the "lost copy" and "swap" problems).
//
// Common mistakes:
//   * Placing phis only at DF(X), without iterating.
//   * Renaming in CFG order instead of dominator tree order, or forgetting
//     to pop the stacks when leaving a block.
//   * Giving a phi one operand per predecessor *block* instead of per
//     predecessor *edge*, or skipping unreachable predecessors.
//   * Promoting an alloca whose address escapes.
//
// REFERENCES
// ----------
//   * R. Cytron, J. Ferrante, B. K. Rosen, M. N. Wegman, F. K. Zadeck.
//     "Efficiently Computing Static Single Assignment Form and the Control
//     Dependence Graph". ACM TOPLAS 13(4), 1991.
//   * Cooper, Torczon. "Engineering a Compiler", chapter on SSA form
//     (minimal, semi-pruned and pruned SSA; out of SSA).
//   * M. Braun et al. "Simple and Efficient Construction of Static Single
//     Assignment Form". CC 2013. An alternative that builds SSA directly
//     while walking the code, without dominance frontiers.
//   * LLVM: llvm/lib/Transforms/Utils/PromoteMemoryToRegister.cpp.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_FOUNDATIONS_TRANSFORMS_SSACONSTRUCTION_H
#define COMPALGO_FOUNDATIONS_TRANSFORMS_SSACONSTRUCTION_H

#include "llvm/IR/PassManager.h"

namespace llvm {
class AllocaInst;
class Function;
} // namespace llvm

namespace compalgo {

/// True if \p AI behaves like a plain variable (section 2): a single-value
/// alloca used only by non-volatile loads of, and stores to, exactly its
/// type. Anything else (a call, pointer arithmetic, the address being
/// stored somewhere) lets the address escape. Reaching definitions
/// (layer 2) uses the same rule to decide what a variable is.
bool isPromotableAlloca(const llvm::AllocaInst *AI);

/// Promotes promotable allocas to SSA values with phi nodes. With Pruned
/// set (`opt -passes=ssa-construction`) phis are placed only where the
/// variable is live (pruned SSA); otherwise
/// (`opt -passes=ssa-construction-minimal`) at the whole iterated dominance
/// frontier (minimal SSA).
class SSAConstructionPass
    : public llvm::OptionalPassInfoMixin<SSAConstructionPass> {
  bool Pruned;

public:
  explicit SSAConstructionPass(bool Pruned) : Pruned(Pruned) {}
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_FOUNDATIONS_TRANSFORMS_SSACONSTRUCTION_H
