//===- SSADominance.cpp - Check the SSA dominance property ----------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Checks that every def dominates all its uses. The explanation, with a
// worked example, is in include/CompAlgo/Foundations/Analysis/SSADominance.h;
// the section numbers below refer to it.
//
// SSADominancePrinterPass prints a summary line per function and every
// violation; this is what the lit tests check:
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes='print<ssa-dominance>' \
//         -disable-output test.ll
//   SSA dominance check for function 'use_without_phi': 4 uses checked,
//   1 violation
//     def: %x = add i32 %a, 1
//       does not dominate use: %y = add i32 %x, 2 [operand 0]
//
// (The first line is printed as one line.)
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Foundations/Analysis/SSADominance.h"

#include "llvm/IR/Dominators.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/Support/raw_ostream.h"

using namespace llvm;

namespace compalgo {

bool SSADominanceCheck::defDominatesUse(const Use &U,
                                        const DomTree<BasicBlock *> &DT) {
  // Arguments (and constants) are not defined by an instruction: they
  // dominate every use.
  auto *Def = dyn_cast<Instruction>(U.get());
  if (!Def)
    return true;
  auto *User = cast<Instruction>(U.getUser());

  // Find the use point. Rule (b): a phi uses its incoming value at the end
  // of the incoming block. Rule (a): any other instruction uses its
  // operands where it stands.
  auto *Phi = dyn_cast<PHINode>(User);
  BasicBlock *UseBB = Phi ? Phi->getIncomingBlock(U) : User->getParent();
  BasicBlock *DefBB = Def->getParent();

  // Rule (c): unreachable blocks have no place in the dominator tree. A use
  // there is always fine; a def there cannot dominate a reachable use.
  if (!DT.contains(UseBB))
    return true;
  if (!DT.contains(DefBB))
    return false;

  // Different blocks: block dominance decides (strict, since they differ).
  if (DefBB != UseBB)
    return DT.dominates(DefBB, UseBB);

  // Same block. A phi's use point is the end of the block, after every
  // instruction in it, including Def.
  if (Phi)
    return true;
  // An ordinary use: Def must come first. An instruction that uses itself
  // fails this, as it must: it does not come before itself.
  return Def->comesBefore(User);
}

SSADominanceCheck::SSADominanceCheck(const DefUseChains &Chains,
                                     const DomTree<BasicBlock *> &DT) {
  // Section 3: one check per use.
  for (const Value *Def : Chains.defs())
    for (const Use *U : Chains.uses(Def)) {
      ++NumUsesChecked;
      if (!defDominatesUse(*U, DT))
        Violations.push_back(U);
    }
}

AnalysisKey SSADominanceAnalysis::Key;

#ifndef NDEBUG
/// Self-check, run on every test in builds with assertions enabled, so a bug
/// shows up as an assertion failure even if a test's expected output was
/// written wrongly.
///
/// llvm::DominatorTree::dominates(Def, Use) is the test LLVM's verifier
/// uses. It must give the same verdict for every use, except for values
/// defined by invoke or callbr, which this lesson leaves out.
static void verify(const DefUseChains &Chains, const DomTree<BasicBlock *> &DT,
                   Function &F) {
  DominatorTree LLVMDT(F);
  for (const Value *Def : Chains.defs()) {
    if (isa<InvokeInst, CallBrInst>(Def))
      continue;
    for (const Use *U : Chains.uses(Def))
      assert(SSADominanceCheck::defDominatesUse(*U, DT) ==
                 LLVMDT.dominates(U->get(), *U) &&
             "verdict disagrees with llvm::DominatorTree::dominates");
  }
}
#endif

SSADominanceAnalysis::Result
SSADominanceAnalysis::run(Function &F, FunctionAnalysisManager &FAM) {
  // This analysis is built on two earlier ones, which the analysis manager
  // computes (or reuses) for us.
  auto &Chains = FAM.getResult<DefUseAnalysis>(F);
  auto &DT = FAM.getResult<DomTreeAnalysis>(F);
#ifndef NDEBUG
  verify(Chains, DT, F);
#endif
  return SSADominanceCheck(Chains, DT);
}

PreservedAnalyses SSADominancePrinterPass::run(Function &F,
                                               FunctionAnalysisManager &FAM) {
  // A declaration has no body, hence nothing to check.
  if (F.isDeclaration())
    return PreservedAnalyses::all();

  auto &Check = FAM.getResult<SSADominanceAnalysis>(F);
  ArrayRef<const Use *> Violations = Check.violations();
  OS << "SSA dominance check for function '" << F.getName()
     << "': " << Check.numUsesChecked() << " uses checked, ";
  if (Violations.empty())
    OS << "all dominated by their defs\n";
  else
    OS << Violations.size()
       << (Violations.size() == 1 ? " violation\n" : " violations\n");

  for (const Use *U : Violations) {
    OS << "  def: ";
    printDef(OS, U->get());
    OS << "\n    does not dominate use: ";
    printUse(OS, U);
    OS << '\n';
  }

  // Printing changes nothing in the IR.
  return PreservedAnalyses::all();
}

} // namespace compalgo
