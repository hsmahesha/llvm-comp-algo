//===- VeryBusyExprs.cpp - Very busy (anticipated) expressions ------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Very busy expressions as a client of the dataflow framework. The
// explanation, with a worked example and the contrast with available
// expressions, is in include/CompAlgo/Dataflow/Analysis/VeryBusyExprs.h;
// the section numbers below refer to it.
//
// VeryBusyExprsPrinterPass prints the numbered expressions, the sets at
// the start and end of every block, and the hoisting opportunities; this
// is what the lit tests check:
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes='print<very-busy-exprs>' \
//         -disable-output test.ll
//   Very busy expressions for function 'worked_example':
//     expressions:
//       e0: add %a, %b
//       ...
//     %entry
//       very-busy-in:  e0
//       very-busy-out: e0
//     ...
//     hoistable:
//       e0 to the end of %entry
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Dataflow/Analysis/VeryBusyExprs.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Function.h"
#include "llvm/Support/raw_ostream.h"

using namespace llvm;

namespace compalgo {

VeryBusyExprs::VeryBusyExprs(Function &F) : Table(F) {
  const unsigned NumExprs = Table.expressions().size();

  // Section 3: the expressions killed by the definition of each value, i.e.
  // those having it as an operand.
  DenseMap<const Value *, BitVector> UsersOf;
  for (unsigned E = 0; E != NumExprs; ++E)
    for (Value *Op : Table.expressions()[E]->operands()) {
      BitVector &Users = UsersOf[Op];
      Users.resize(NumExprs);
      Users.set(E);
    }
  // Everything instruction I kills (section 3).
  auto KilledBy = [&](const Instruction &I) {
    BitVector Killed(NumExprs);
    auto It = UsersOf.find(&I);
    if (It != UsersOf.end())
      Killed |= It->second;
    if (int L = Table.killedByStore(&I); L >= 0)
      Killed.set(L);
    return Killed;
  };

  // Section 4: the dataflow problem.
  DataflowProblem P;
  P.Direction = DataflowDirection::Backward;
  P.Meet = MeetOperator::Intersection; // Sets start full (the framework).
  P.NumFacts = NumExprs;
  P.Boundary = BitVector(NumExprs); // Nothing computed after a return.

  for (BasicBlock &BB : F) {
    // Walk backward: first what I kills, then what I computes.
    BitVector Gen(NumExprs), Kill(NumExprs);
    for (Instruction &I : reverse(BB)) {
      BitVector Killed = KilledBy(I);
      Gen.reset(Killed);
      Kill |= Killed;
      if (int E = Table.numberOf(&I); E >= 0)
        Gen.set(E);
    }
    P.Gen[&BB] = std::move(Gen);
    P.Kill[&BB] = std::move(Kill);
  }

  Result = solveDataflow(F, P);

  // Section 5: very busy at the end of a branching block, not computed in
  // it.
  for (BasicBlock &BB : F) {
    if (succ_size(&BB) < 2)
      continue;
    BitVector Candidates = Result.Out[&BB];
    for (Instruction &I : BB)
      if (int E = Table.numberOf(&I); E >= 0)
        Candidates.reset(E);
    for (unsigned E : Candidates.set_bits())
      Hoists.push_back({&BB, E});
  }
}

AnalysisKey VeryBusyExprsAnalysis::Key;

#ifndef NDEBUG
/// Self-check, run on every test in builds with assertions enabled, so a bug
/// shows up as an assertion failure even if a test's expected output was
/// written wrongly.
///
/// Checks the definition itself (section 1), one expression and one point
/// at a time: walk forward from the point along every path. A path is fine
/// when it meets a computation of the expression; it fails when it meets
/// an instruction that kills it, or reaches the end of an exit block. The
/// expression is very busy iff no path fails. (The mirror image of the
/// check in AvailableExprs.cpp.)
static void verify(const VeryBusyExprs &Ours, Function &F) {
  const ExpressionTable &Table = Ours.table();
  // What instruction I does to expression E: +1 computes it, -1 kills it
  // (defines an operand, or stores to the loaded variable), 0 neither.
  auto Effect = [&](Instruction &I, unsigned E) {
    if (Table.numberOf(&I) == static_cast<int>(E))
      return 1;
    if (is_contained(Table.expressions()[E]->operands(), &I) ||
        Table.killedByStore(&I) == static_cast<int>(E))
      return -1;
    return 0;
  };
  // The effect of the first instruction from Start on (none if Start is
  // null) that computes or kills E.
  auto FirstEffect = [&](BasicBlock *BB, Instruction *Start, unsigned E) {
    if (!Start)
      return 0;
    for (Instruction &I : make_range(Start->getIterator(), BB->end()))
      if (int Eff = Effect(I, E))
        return Eff;
    return 0;
  };
  // Is E very busy just before Start in BB (at BB's end if Start is null)?
  auto IsVeryBusy = [&](BasicBlock *BB, Instruction *Start, unsigned E) {
    if (int Eff = FirstEffect(BB, Start, E))
      return Eff > 0;
    if (succ_empty(BB))
      return false; // A path to the exit that never computed E.
    SmallVector<BasicBlock *, 8> Worklist(successors(BB));
    DenseSet<BasicBlock *> Visited;
    while (!Worklist.empty()) {
      BasicBlock *Succ = Worklist.pop_back_val();
      if (!Visited.insert(Succ).second)
        continue;
      int Eff = FirstEffect(Succ, &Succ->front(), E);
      if (Eff < 0 || (Eff == 0 && succ_empty(Succ)))
        return false;
      if (Eff == 0)
        Worklist.append(succ_begin(Succ), succ_end(Succ));
    }
    return true;
  };

  for (BasicBlock &BB : F)
    for (unsigned E = 0, N = Table.expressions().size(); E != N; ++E) {
      assert(IsVeryBusy(&BB, &BB.front(), E) == Ours.veryBusyIn(&BB).test(E) &&
             "very-busy-in differs from the walk over the paths");
      assert(IsVeryBusy(&BB, nullptr, E) == Ours.veryBusyOut(&BB).test(E) &&
             "very-busy-out differs from the walk over the paths");
    }
}
#endif

VeryBusyExprs VeryBusyExprsAnalysis::run(Function &F,
                                         FunctionAnalysisManager &) {
  VeryBusyExprs VB(F);
#ifndef NDEBUG
  verify(VB, F);
#endif
  return VB;
}

/// Prints a set as ` e0 e2`, or ` none` if it is empty.
static void printSet(raw_ostream &OS, const BitVector &Set) {
  if (Set.none())
    OS << " none";
  for (unsigned E : Set.set_bits())
    OS << " e" << E;
}

PreservedAnalyses VeryBusyExprsPrinterPass::run(Function &F,
                                                FunctionAnalysisManager &FAM) {
  // A declaration has no body, hence no CFG.
  if (F.isDeclaration())
    return PreservedAnalyses::all();

  auto &VB = FAM.getResult<VeryBusyExprsAnalysis>(F);
  const ExpressionTable &Table = VB.table();
  OS << "Very busy expressions for function '" << F.getName() << "':\n";
  if (Table.expressions().empty()) {
    OS << "  no expressions\n";
    return PreservedAnalyses::all();
  }

  OS << "  expressions:\n";
  for (unsigned E = 0, N = Table.expressions().size(); E != N; ++E) {
    OS << "    e" << E << ": ";
    Table.print(OS, E);
    OS << '\n';
  }

  for (BasicBlock &BB : F) {
    OS << "  ";
    BB.printAsOperand(OS, /*PrintType=*/false);
    OS << "\n    very-busy-in: ";
    printSet(OS, VB.veryBusyIn(&BB));
    OS << "\n    very-busy-out:";
    printSet(OS, VB.veryBusyOut(&BB));
    OS << '\n';
  }

  OS << "  hoistable:";
  if (VB.hoists().empty())
    OS << " none";
  OS << '\n';
  for (const VeryBusyExprs::Hoist &H : VB.hoists()) {
    OS << "    e" << H.Expr << " to the end of ";
    H.Block->printAsOperand(OS, /*PrintType=*/false);
    OS << '\n';
  }

  // Printing changes nothing in the IR.
  return PreservedAnalyses::all();
}

} // namespace compalgo
