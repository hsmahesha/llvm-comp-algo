//===- DefUse.h - SSA def-use chains ----------------------------*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Def-use chains on SSA form: for every value, the list of places that use
// it.
//
// This lesson builds on SSA construction (SSAConstruction.h). It is short
// on code: in SSA, def-use chains are almost free. The point is to see *why*
// they are free, how LLVM stores them, and why so many later optimizations
// are built on them.
//
// 1. WHAT ARE DEF-USE AND USE-DEF CHAINS?
// ---------------------------------------
// A *definition* (def) writes a value; a *use* reads it. Two questions come
// up all the time in a compiler:
//
//   * use-def: "this operand reads a value; which definition wrote it?"
//   * def-use: "this definition writes a value; who reads it?"
//
// The answers, stored for the whole function, are the use-def chains and
// the def-use chains. They are the same set of (def, use) pairs, indexed
// from the two ends.
//
// 2. WHY SSA MAKES THEM SIMPLE
// ----------------------------
// Without SSA, a variable can be assigned in many places, and which
// assignment a use sees depends on the path taken:
//
//   if (c) x = 1;     // def d1
//   else   x = 2;     // def d2
//   y = x + 1;        // use of x: reached by d1 AND d2
//   z = x * 2;        // use of x: reached by d1 AND d2
//
// So each use has a *set* of definitions, found by a dataflow analysis
// called reaching definitions (layer 2 of this repository). The chains can
// be large: n assignments of x that all reach m uses of x give n * m
// (def, use) pairs.
//
// In SSA, each value has exactly one definition, and a phi merges the
// values where paths meet:
//
//   then: x1 = 1
//   else: x2 = 2
//   join: x3 = phi [x1, then], [x2, else]
//         y = x3 + 1
//         z = x3 * 2
//
// Now:
//   * use-def is trivial: an SSA value *is* its definition. The operand
//     `x3` points straight at the phi that defines it. No analysis needed.
//   * def-use is one list per value, and the total size of all lists is
//     the number of operands in the function: linear, never n * m. In the
//     example, the phi stands in for the n * m pairs: n pairs into the phi,
//     m pairs out of it.
//
// This is one of the main reasons compilers use SSA.
//
// 3. HOW LLVM STORES THEM
// -----------------------
// LLVM keeps both directions in the IR itself, always up to date:
//
//   * llvm::Value: anything that can be used as an operand: instructions,
//     function arguments, constants, globals, basic blocks.
//   * llvm::User: a Value that has operands. Every Instruction is a User.
//   * llvm::Use: one operand slot of one User. It points at the Value it
//     reads (Use::get()) and knows its User and operand number
//     (Use::getUser(), Use::getOperandNo()).
//
// Use-def is the User's operand list: I.operands(), or I.getOperand(N).
// Def-use is the Value's *use list*: V.uses() walks every Use that reads V,
// and V.users() walks the Users. Each Use is also a node in a linked list
// that hangs off the Value it reads. Setting an operand
// (Use::set(), User::setOperand()) unlinks the Use from the old value's
// list and links it into the new one, so the chains never go stale.
//
// That is what makes V.replaceAllUsesWith(New) (RAUW) cheap: walk V's use
// list and point every Use at New. It is how most transforms rewrite code:
// "this value is really that one" becomes a single call.
//
// Two details to remember:
//   * A user that reads the same value twice (`add %x, %x`) appears twice
//     in the use list: once per Use, i.e. once per operand slot.
//   * A phi's use of an incoming value counts as a use at the *end of the
//     incoming block*, not in the phi's own block. That is how "every
//     definition dominates its uses" still holds around loops.
//
// 4. THE ALGORITHM: BUILDING THE CHAINS OURSELVES
// -----------------------------------------------
// LLVM already gives us def-use through use lists. To see that nothing
// magic is going on, this analysis builds the chains itself, from the
// use-def direction only (the operand lists), and checks the result
// against LLVM's use lists.
//
// The idea is to turn use-def around: every operand slot "U of instruction
// I reads value V" is also the fact "V is used by U", so add U to V's list.
//
//   1. Collect the defs: the function's arguments, then every instruction
//      that produces a value (not void: `store`, `br`, `ret` produce
//      nothing), in program order. Give each an empty use list.
//   2. For every instruction I, for every operand slot U of I: if U reads
//      one of the defs, append U to that def's list.
//
// Operands that are constants, globals or basic blocks (branch targets) are
// skipped: they are not defined inside the function.
//
// Why two separate walks? Step 2 can meet a use *before* its def in block
// order: a phi in a loop header reads a value defined further down, in the
// loop body, along the back edge. SSA says each def dominates its uses, but
// block order is not dominance order, and a phi's use sits on the
// incoming edge. Collecting all defs first avoids the problem.
//
// Cost: O(number of instructions + number of operands), one look at each.
//
// Worked example: a loop that sums 0 + 1 + ... + (n - 1).
//
//   entry:  br label %header
//   header: %i = phi i32 [ 0, %entry ], [ %i.next, %body ]
//           %s = phi i32 [ 0, %entry ], [ %s.next, %body ]
//           %c = icmp slt i32 %i, %n
//           br i1 %c, label %body, label %exit
//   body:   %s.next = add i32 %s, %i
//           %i.next = add i32 %i, 1
//           br label %header
//   exit:   ret i32 %s
//
// Step 1 collects %n (argument), %i, %s, %c, %s.next, %i.next. Step 2
// walks the operands in program order:
//
//   %i phi:  reads %i.next          -> %i.next: [%i, from %body]
//            (%i.next is defined later; see "why two walks")
//   %s phi:  reads %s.next          -> %s.next: [%s, from %body]
//   %c:      reads %i, %n           -> %i: [%c op 0]; %n: [%c op 1]
//   br:      reads %c               -> %c: [br op 0]
//   %s.next: reads %s, %i           -> %s: [%s.next op 0]; %i: += %s.next
//   %i.next: reads %i               -> %i: += [%i.next op 0]
//   ret:     reads %s               -> %s: += [ret op 0]
//
// Final chains:
//
//   def        uses
//   %n         %c (operand 1)
//   %i         %c (operand 0), %s.next (operand 1), %i.next (operand 0)
//   %s         %s.next (operand 0), ret (operand 0)
//   %c         br (operand 0)
//   %s.next    %s phi (incoming from %body)
//   %i.next    %i phi (incoming from %body)
//
// Note the cycles through the phis: %i -> %i.next -> %i. Sparse algorithms
// that follow these chains must expect to come back to a value they have
// already seen; that is why they use a worklist.
//
// 5. WHAT DEF-USE CHAINS ARE USED FOR
// -----------------------------------
// They make optimizations *sparse*: instead of rescanning the whole function
// after a change, follow the chains from the value that changed.
//
//   * Dead code elimination (layer 1): a value with an empty use list, from
//     an instruction without side effects, can be deleted. Deleting it may
//     empty its operands' lists too, so push those on a worklist.
//   * Constant propagation, SCCP (layer 3): when a value becomes a known
//     constant, only its users need to be looked at again.
//   * Copy propagation and simplification: when an instruction simplifies
//     to an existing value, RAUW it with that value.
//   * Questions such as "is this value used outside the loop?" or "does
//     this pointer escape?" are walks over use lists.
//
// 6. INTERVIEW NOTES
// ------------------
// Key facts:
//   * use-def: from a use to its definition(s); def-use: from a definition
//     to its uses. Same pairs, two indexes.
//   * In SSA each use has exactly one def, so use-def is just the operand,
//     and def-use chains have linear total size. Without SSA they come from
//     reaching definitions and can be quadratic.
//   * LLVM: Value / User / Use. Operands give use-def; V.uses() and
//     V.users() give def-use; Use::set() keeps both in sync; RAUW rewrites
//     all uses of a value in one call.
//   * A phi's operand is used at the end of the matching predecessor.
//
// Questions you may be asked:
//   * "How do you find all uses of a value in LLVM?" V.uses() for the
//     operand slots, V.users() for the instructions (a user appears once
//     per operand slot that reads V).
//   * "Why are def-use chains cheap in SSA?" One def per value; the phi
//     replaces the n * m cross product by n + m edges (section 2).
//   * "How does replaceAllUsesWith work?" Walk the use list, point each Use
//     at the new value; each Use moves to the new value's list.
//   * "Build def-use chains from operands." Two walks: collect the defs,
//     then append every operand slot to its def's list (section 4).
//   * "How would you find dead instructions?" Empty use list and no side
//     effects; use a worklist, since removing one can make others dead.
//
// Common mistakes:
//   * Attaching uses in one walk and missing uses that appear before the
//     def in block order (phis along back edges).
//   * Treating a user that reads a value twice as a single use; it is two
//     Uses.
//   * Thinking a phi's use happens in the phi's block (it happens at the
//     end of the incoming block).
//   * Treating "no uses" as "dead" for instructions with side effects
//     (stores, calls): those have no uses either, but must stay.
//   * Changing operands while iterating over a use list: the list changes
//     under the iterator. Copy the users first, or use RAUW.
//
// REFERENCES
// ----------
//   * Cooper, Torczon. "Engineering a Compiler", chapters on SSA form and
//     on data-flow analysis (reaching definitions, def-use chains).
//   * R. Cytron et al. "Efficiently Computing Static Single Assignment Form
//     and the Control Dependence Graph". ACM TOPLAS 13(4), 1991.
//   * LLVM Programmer's Manual, "Iterating over def-use & use-def chains".
//   * LLVM: llvm/include/llvm/IR/Value.h, User.h and Use.h.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_FOUNDATIONS_ANALYSIS_DEFUSE_H
#define COMPALGO_FOUNDATIONS_ANALYSIS_DEFUSE_H

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/PassManager.h"

namespace llvm {
class Function;
class Use;
class Value;
class raw_ostream;
} // namespace llvm

namespace compalgo {

/// The def-use chains of one function in SSA form, built from the operand
/// lists only (section 4).
class DefUseChains {
public:
  /// Builds the chains for \p F.
  explicit DefUseChains(const llvm::Function &F);

  /// The defs: arguments, then value-producing instructions, in program
  /// order.
  llvm::ArrayRef<const llvm::Value *> defs() const { return Defs; }

  /// The uses of \p Def, in program order. Each Use is one operand slot of
  /// one instruction. \p Def must be one of defs().
  llvm::ArrayRef<const llvm::Use *> uses(const llvm::Value *Def) const;

private:
  llvm::SmallVector<const llvm::Value *, 32> Defs;
  llvm::DenseMap<const llvm::Value *, llvm::SmallVector<const llvm::Use *, 4>>
      Chains;
};

/// Prints a def: an argument as `i32 %n (argument)`, an instruction as its
/// IR text.
void printDef(llvm::raw_ostream &OS, const llvm::Value *Def);

/// Prints a use: the instruction that reads the value, then which operand
/// slot. For a phi, the slot is named by its incoming block, since that is
/// where the use happens (section 3).
void printUse(llvm::raw_ostream &OS, const llvm::Use *U);

/// Computes the def-use chains of a function. In builds with assertions
/// enabled, checks them against LLVM's own use lists.
class DefUseAnalysis : public llvm::AnalysisInfoMixin<DefUseAnalysis> {
  friend llvm::AnalysisInfoMixin<DefUseAnalysis>;
  static llvm::AnalysisKey Key;

public:
  using Result = DefUseChains;
  Result run(llvm::Function &F, llvm::FunctionAnalysisManager &FAM);
};

/// Prints the def-use chains: `opt -passes='print<def-use>'`.
class DefUsePrinterPass
    : public llvm::OptionalPassInfoMixin<DefUsePrinterPass> {
  llvm::raw_ostream &OS;

public:
  explicit DefUsePrinterPass(llvm::raw_ostream &OS) : OS(OS) {}
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_FOUNDATIONS_ANALYSIS_DEFUSE_H
