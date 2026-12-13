//===- DefUse.cpp - SSA def-use chains ------------------------------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Builds def-use chains from the operand lists. The explanation, with a
// worked example, is in include/CompAlgo/Foundations/Analysis/DefUse.h; the
// section numbers below refer to it.
//
// DefUsePrinterPass prints every def followed by its uses; this is what the
// lit tests check:
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes='print<def-use>' \
//         -disable-output test.ll
//   Def-use chains for function 'loop_sum':
//     def: i32 %n (argument)
//       use: %c = icmp slt i32 %i, %n [operand 1]
//     def: %i = phi i32 [ 0, %entry ], [ %i.next, %body ]
//       use: %c = icmp slt i32 %i, %n [operand 0]
//       ...
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Foundations/Analysis/DefUse.h"

#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/Support/raw_ostream.h"

#include <string>

using namespace llvm;

namespace compalgo {

DefUseChains::DefUseChains(const Function &F) {
  // Step 1: collect the defs, each with an empty use list. Arguments first,
  // then every instruction that produces a value. Void instructions (store,
  // br, ret, calls returning void) define nothing.
  auto AddDef = [&](const Value *V) {
    Defs.push_back(V);
    Chains[V]; // Creates the empty list.
  };
  for (const Argument &A : F.args())
    AddDef(&A);
  for (const BasicBlock &BB : F)
    for (const Instruction &I : BB)
      if (!I.getType()->isVoidTy())
        AddDef(&I);

  // Step 2: turn use-def around. Every operand slot U of I that reads one of
  // our defs is a use of that def. This must be a separate walk from step 1:
  // a phi can read a value defined later in block order, along a back edge
  // (section 4).
  //
  // Operands that are not our defs (constants, globals, basic blocks used as
  // branch targets) are not found in Chains and are skipped.
  for (const BasicBlock &BB : F)
    for (const Instruction &I : BB)
      for (const Use &U : I.operands()) {
        auto It = Chains.find(U.get());
        if (It != Chains.end())
          It->second.push_back(&U);
      }
}

ArrayRef<const Use *> DefUseChains::uses(const Value *Def) const {
  auto It = Chains.find(Def);
  assert(It != Chains.end() && "not a def of this function");
  return It->second;
}

AnalysisKey DefUseAnalysis::Key;

#ifndef NDEBUG
/// Self-check, run on every test in builds with assertions enabled, so a bug
/// shows up as an assertion failure even if a test's expected output was
/// written wrongly.
///
/// LLVM keeps its own def-use chains: the use list of every value
/// (section 3). Ours must contain exactly the same Uses. The order may
/// differ, as LLVM's list is in the order the uses were created.
static void verify(const DefUseChains &Chains) {
  for (const Value *Def : Chains.defs()) {
    ArrayRef<const Use *> Ours = Chains.uses(Def);
    SmallPtrSet<const Use *, 8> OurUses(Ours.begin(), Ours.end());
    unsigned NumLLVMUses = 0;
    for (const Use &U : Def->uses()) {
      assert(OurUses.contains(&U) && "use missing from our chain");
      ++NumLLVMUses;
    }
    assert(NumLLVMUses == Ours.size() && "our chain has extra uses");
  }
}
#endif

DefUseAnalysis::Result DefUseAnalysis::run(Function &F,
                                           FunctionAnalysisManager &) {
  Result Chains(F);
#ifndef NDEBUG
  verify(Chains);
#endif
  return Chains;
}

/// Prints a def: an argument as `i32 %n (argument)`, an instruction as its
/// IR text.
static void printDef(raw_ostream &OS, const Value *Def) {
  if (isa<Argument>(Def)) {
    Def->printAsOperand(OS, /*PrintType=*/true);
    OS << " (argument)";
    return;
  }
  // Instruction::print indents the instruction; drop the indentation.
  std::string Text;
  raw_string_ostream(Text) << *Def;
  OS << StringRef(Text).ltrim();
}

/// Prints a use: the instruction that reads the value, then which operand
/// slot. For a phi, the slot is named by its incoming block, since that is
/// where the use happens (section 3).
static void printUse(raw_ostream &OS, const Use *U) {
  const auto *User = cast<Instruction>(U->getUser());
  printDef(OS, User);
  if (const auto *Phi = dyn_cast<PHINode>(User)) {
    OS << " [incoming from ";
    Phi->getIncomingBlock(*U)->printAsOperand(OS, /*PrintType=*/false);
    OS << ']';
  } else {
    OS << " [operand " << U->getOperandNo() << ']';
  }
}

PreservedAnalyses DefUsePrinterPass::run(Function &F,
                                         FunctionAnalysisManager &FAM) {
  // A declaration has no body, hence no instructions.
  if (F.isDeclaration())
    return PreservedAnalyses::all();

  auto &Chains = FAM.getResult<DefUseAnalysis>(F);
  OS << "Def-use chains for function '" << F.getName() << "':\n";
  for (const Value *Def : Chains.defs()) {
    OS << "  def: ";
    printDef(OS, Def);
    OS << '\n';
    ArrayRef<const Use *> Uses = Chains.uses(Def);
    if (Uses.empty())
      OS << "    (no uses)\n";
    for (const Use *U : Uses) {
      OS << "    use: ";
      printUse(OS, U);
      OS << '\n';
    }
  }

  // Printing changes nothing in the IR.
  return PreservedAnalyses::all();
}

} // namespace compalgo
