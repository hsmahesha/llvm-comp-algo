//===- SSADominance.h - Check the SSA dominance property --------*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The SSA dominance property: every definition dominates all its uses. This
// analysis checks it, use by use.
//
// This lesson closes layer 0 by putting two earlier ones together: the
// dominator tree (DomTree.h) answers "does block A dominate block B?", and
// the def-use chains (DefUse.h) list every use to ask it about.
//
// 1. THE PROPERTY
// ---------------
// SSA form as compilers use it (often called *strict* SSA) requires that
// the definition of every value dominates each of its uses: every path from
// the entry to a use goes through the definition first. So whenever a use
// runs, its value has already been computed, on every path.
//
// Many transforms rely on it, and must keep it true:
//   * Replacing a value by another one (GVN, CSE, simplification) is only
//     allowed if the replacement dominates all the uses it takes over.
//   * Moving an instruction (hoisting, sinking, LICM) must keep it above
//     its uses and below its operands' definitions, in dominance terms.
//   * SSA construction (SSAConstruction.h) gets it for free: renaming walks
//     the dominator tree, so each use sees the nearest dominating def.
//
// LLVM's IR verifier checks this property on every function; when a pass
// breaks it, the verifier reports "Instruction does not dominate all
// uses!". This analysis is our own version of that check.
//
// 2. THE PRECISE RULE
// -------------------
// For a def D in block DB and one of its uses U, find the *use point* and
// check it:
//
//   a. U is an operand of an ordinary (non-phi) instruction I in block UB:
//        - if DB == UB, D must come before I in the block;
//        - otherwise DB must dominate UB (strictly, since DB != UB).
//   b. U is the incoming value of a phi for incoming block B: the value is
//      used at the *end* of B, on the edge B -> phi's block. So DB must
//      dominate B. (If DB == B, D is in B and so comes before its end.)
//   c. If the use point is in an unreachable block, the use is fine: no
//      path from the entry reaches it, so "every path goes through D" holds
//      for no paths at all. LLVM accepts even `%x = add i32 %x, 1` there.
//      But a def in an unreachable block cannot dominate a reachable use.
//
// Arguments are defined before the entry block runs, so they dominate every
// use. Constants and globals are not defined in the function at all.
//
// Rule (b) is what lets a loop header phi read a value computed in the loop
// body: `%i = phi [ 0, %entry ], [ %i.next, %body ]` uses %i.next at the end
// of %body, which %i.next's block (%body) dominates. The phi itself comes
// *before* %i.next in the program, but that does not matter.
//
// 3. THE ALGORITHM
// ----------------
// For every def in the def-use chains, for every use: apply the rule of
// section 2, and record the use as a violation if it fails.
//
// Cost: one check per use, so O(number of operands), when each check is
// O(1). Block dominance is O(1) with the DFS numbers of the dominator tree
// (DomTree.h, section 3). "D comes before I in the same block" is a walk
// along the block in the simplest version; LLVM's Instruction::comesBefore
// numbers the instructions of a block once and then answers in O(1).
//
// 4. WORKED EXAMPLE
// -----------------
// A classic bug, in a pass or by hand: using a value from one side of a
// diamond after the join, without a phi.
//
//   entry: br i1 %c, label %then, label %join
//   then:  %x = add i32 %a, 1
//          br label %join
//   join:  %y = add i32 %x, 2       ; uses %x
//          ret i32 %y
//
//   Def   Use                 Use point   Check                      OK?
//   %x    %y, operand 0       join        then dominates join?       no
//   %y    ret, operand 0      join        same block, %y before ret  yes
//
// %x is computed only on the path through %then, but %y also runs on the
// path entry -> join. The fix is a phi in %join:
//
//   join:  %x2 = phi i32 [ %x, %then ], [ 0, %entry ]
//          %y = add i32 %x2, 2
//
// Now %x's only use is the phi's entry for %then, with use point "end of
// then", and %then dominates itself: rule (b) holds.
//
// 5. INTERVIEW NOTES
// ------------------
// Key facts:
//   * Strict SSA: each def dominates all its uses. LLVM's verifier enforces
//     it ("Instruction does not dominate all uses!").
//   * A phi operand is used at the end of its incoming block, not in the
//     phi's block.
//   * Same block: the def must come first. An instruction does not
//     dominate itself (except in unreachable code, where anything goes).
//   * Unreachable uses are always fine; LLVM's verifier accepts them.
//
// Questions you may be asked:
//   * "What invariant does SSA maintain, and how would you verify it?"
//     Sections 1-3: walk the def-use chains, check dominance per use.
//   * "Can I replace every use of A with B?" Only if B dominates each of
//     those uses (and computes the same value).
//   * "Why can a phi use a value defined later in the program?" Rule (b).
//   * "Is this IR valid?" Check each use with the rules, as in section 4.
//
// Common mistakes:
//   * Checking a phi operand in the phi's block instead of at the end of
//     the incoming block (this wrongly rejects every loop).
//   * Treating same-block uses as fine without checking the order.
//   * Forgetting unreachable blocks, which have no place in the dominator
//     tree.
//
// Out of scope: values defined by `invoke` and `callbr`. Their result
// exists only on some outgoing edges (an invoke's value only on its normal
// edge), which needs a dominance test on edges rather than blocks.
//
// REFERENCES
// ----------
//   * R. Cytron et al. "Efficiently Computing Static Single Assignment Form
//     and the Control Dependence Graph". ACM TOPLAS 13(4), 1991.
//   * B. Boissinot et al. "Revisiting Out-of-SSA Translation for
//     Correctness, Code Quality, and Efficiency". CGO 2009 (strict SSA and
//     the dominance property).
//   * LLVM: DominatorTree::dominates(const Value *, const Use &) in
//     llvm/lib/IR/Dominators.cpp, and the verifier's check in
//     llvm/lib/IR/Verifier.cpp.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_FOUNDATIONS_ANALYSIS_SSADOMINANCE_H
#define COMPALGO_FOUNDATIONS_ANALYSIS_SSADOMINANCE_H

#include "CompAlgo/Foundations/Analysis/DefUse.h"
#include "CompAlgo/Foundations/Analysis/DomTree.h"

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/PassManager.h"

namespace llvm {
class BasicBlock;
class Function;
class Use;
class raw_ostream;
} // namespace llvm

namespace compalgo {

/// The result of checking every use of a function (section 3).
class SSADominanceCheck {
public:
  SSADominanceCheck(const DefUseChains &Chains,
                    const DomTree<llvm::BasicBlock *> &DT);

  /// Section 2: does the def that \p U reads dominate the use point of
  /// \p U? Not meant for values defined by invoke or callbr.
  static bool defDominatesUse(const llvm::Use &U,
                              const DomTree<llvm::BasicBlock *> &DT);

  unsigned numUsesChecked() const { return NumUsesChecked; }

  /// The uses whose def does not dominate them, in def-use chain order.
  llvm::ArrayRef<const llvm::Use *> violations() const { return Violations; }

private:
  unsigned NumUsesChecked = 0;
  llvm::SmallVector<const llvm::Use *, 4> Violations;
};

/// Checks the SSA dominance property of a function, using DefUseAnalysis
/// and DomTreeAnalysis. In builds with assertions enabled, checks every
/// verdict against llvm::DominatorTree.
class SSADominanceAnalysis
    : public llvm::AnalysisInfoMixin<SSADominanceAnalysis> {
  friend llvm::AnalysisInfoMixin<SSADominanceAnalysis>;
  static llvm::AnalysisKey Key;

public:
  using Result = SSADominanceCheck;
  Result run(llvm::Function &F, llvm::FunctionAnalysisManager &FAM);
};

/// Prints the result: `opt -passes='print<ssa-dominance>'`.
class SSADominancePrinterPass
    : public llvm::OptionalPassInfoMixin<SSADominancePrinterPass> {
  llvm::raw_ostream &OS;

public:
  explicit SSADominancePrinterPass(llvm::raw_ostream &OS) : OS(OS) {}
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_FOUNDATIONS_ANALYSIS_SSADOMINANCE_H
