//===- AvailableExprs.cpp - Available expressions, on SSA -----------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Available expressions as a client of the dataflow framework. The
// explanation, with a worked example and the differences from the textbook
// version, is in include/CompAlgo/Dataflow/Analysis/AvailableExprs.h; the
// section numbers below refer to it.
//
// AvailableExprsPrinterPass prints the numbered expressions, the sets at
// the start and end of every block, and the redundant instructions; this
// is what the lit tests check:
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes='print<available-exprs>' \
//         -disable-output test.ll
//   Available expressions for function 'worked_example':
//     expressions:
//       e0: load %x
//       e1: add %a, %b
//       e2: mul %a, %b
//     %entry
//       available-in:  none
//       available-out: e0
//     ...
//     redundant:
//       %t3 in %join: e1
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Dataflow/Analysis/AvailableExprs.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Function.h"
#include "llvm/Support/raw_ostream.h"

using namespace llvm;

namespace compalgo {

AvailableExprs::AvailableExprs(Function &F) : Table(F) {
  // Section 5: the dataflow problem. The expressions (section 4) are
  // numbered by ExpressionTable.
  const unsigned NumExprs = Table.expressions().size();
  DataflowProblem P;
  P.Direction = DataflowDirection::Forward;
  P.Meet = MeetOperator::Intersection; // Sets start full (the framework).
  P.NumFacts = NumExprs;
  P.Boundary = BitVector(NumExprs); // Nothing computed before the entry.

  for (BasicBlock &BB : F) {
    BitVector Gen(NumExprs), Kill(NumExprs);
    for (Instruction &I : BB) {
      if (int E = Table.numberOf(&I); E >= 0) {
        Gen.set(E);
      } else if (int L = Table.killedByStore(&I); L >= 0) {
        // The only kill on SSA (section 3): a store makes earlier loads of
        // its variable stale, whether computed before B or earlier in B.
        Kill.set(L);
        Gen.reset(L);
      }
    }
    P.Gen[&BB] = std::move(Gen);
    P.Kill[&BB] = std::move(Kill);
  }

  Result = solveDataflow(F, P);

  // Walk each block forward from In(B) to find the redundant instructions.
  for (BasicBlock &BB : F) {
    BitVector Current = Result.In[&BB];
    for (Instruction &I : BB) {
      if (int E = Table.numberOf(&I); E >= 0) {
        if (Current.test(E))
          Redundant.push_back(&I);
        Current.set(E);
      } else if (int L = Table.killedByStore(&I); L >= 0) {
        Current.reset(L);
      }
    }
  }
}

AnalysisKey AvailableExprsAnalysis::Key;

#ifndef NDEBUG
/// Self-check, run on every test in builds with assertions enabled, so a bug
/// shows up as an assertion failure even if a test's expected output was
/// written wrongly.
///
/// Checks the definition itself (section 1), one expression and one point
/// at a time: walk backward from the point along every path. A path is
/// fine when it meets a computation of the expression; it fails when it
/// meets a store that kills it, or gets back to the start of the entry
/// block. The expression is available iff no path fails.
static void verify(const AvailableExprs &Ours, Function &F) {
  const ExpressionTable &Table = Ours.table();
  // What instruction I does to expression E: +1 computes it, -1 kills it,
  // 0 neither.
  auto Effect = [&](Instruction &I, unsigned E) {
    if (Table.numberOf(&I) == static_cast<int>(E))
      return 1;
    if (Table.killedByStore(&I) == static_cast<int>(E))
      return -1;
    return 0;
  };
  // The effect of the last instruction before End (all of BB if End is
  // null) that computes or kills E.
  auto LastEffect = [&](BasicBlock *BB, Instruction *End, unsigned E) {
    int Last = 0;
    for (Instruction &I : *BB) {
      if (&I == End)
        break;
      if (int Eff = Effect(I, E))
        Last = Eff;
    }
    return Last;
  };
  // Is E available just before End in BB?
  auto IsAvailable = [&](BasicBlock *BB, Instruction *End, unsigned E) {
    if (int Eff = LastEffect(BB, End, E))
      return Eff > 0;
    if (BB == &F.getEntryBlock())
      return false; // A path from the entry that never computed E.
    SmallVector<BasicBlock *, 8> Worklist(predecessors(BB));
    DenseSet<BasicBlock *> Visited;
    while (!Worklist.empty()) {
      BasicBlock *Pred = Worklist.pop_back_val();
      if (!Visited.insert(Pred).second)
        continue;
      int Eff = LastEffect(Pred, nullptr, E);
      if (Eff < 0 || (Eff == 0 && Pred == &F.getEntryBlock()))
        return false;
      if (Eff == 0)
        Worklist.append(pred_begin(Pred), pred_end(Pred));
    }
    return true;
  };

  DenseSet<const Instruction *> Redundant(Ours.redundant().begin(),
                                          Ours.redundant().end());
  for (BasicBlock &BB : F) {
    // The sets at the start of every block...
    Instruction *First = &BB.front();
    for (unsigned E = 0, N = Table.expressions().size(); E != N; ++E)
      assert(IsAvailable(&BB, First, E) == Ours.availableIn(&BB).test(E) &&
             "available-in differs from the walk over the paths");
    // ...and each instruction's redundancy.
    for (Instruction &I : BB) {
      int E = Table.numberOf(&I);
      if (E >= 0)
        assert(IsAvailable(&BB, &I, E) == Redundant.contains(&I) &&
               "redundancy differs from the walk over the paths");
    }
  }
}
#endif

AvailableExprs AvailableExprsAnalysis::run(Function &F,
                                           FunctionAnalysisManager &) {
  AvailableExprs AE(F);
#ifndef NDEBUG
  verify(AE, F);
#endif
  return AE;
}

/// Prints a set as ` e0 e2`, or ` none` if it is empty.
static void printSet(raw_ostream &OS, const BitVector &Set) {
  if (Set.none())
    OS << " none";
  for (unsigned E : Set.set_bits())
    OS << " e" << E;
}

PreservedAnalyses AvailableExprsPrinterPass::run(Function &F,
                                                 FunctionAnalysisManager &FAM) {
  // A declaration has no body, hence no CFG.
  if (F.isDeclaration())
    return PreservedAnalyses::all();

  auto &AE = FAM.getResult<AvailableExprsAnalysis>(F);
  const ExpressionTable &Table = AE.table();
  OS << "Available expressions for function '" << F.getName() << "':\n";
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
    OS << "\n    available-in: ";
    printSet(OS, AE.availableIn(&BB));
    OS << "\n    available-out:";
    printSet(OS, AE.availableOut(&BB));
    OS << '\n';
  }

  OS << "  redundant:";
  if (AE.redundant().empty())
    OS << " none";
  OS << '\n';
  for (Instruction *I : AE.redundant()) {
    OS << "    ";
    I->printAsOperand(OS, /*PrintType=*/false);
    OS << " in ";
    I->getParent()->printAsOperand(OS, /*PrintType=*/false);
    OS << ": e" << Table.numberOf(I) << '\n';
  }

  // Printing changes nothing in the IR.
  return PreservedAnalyses::all();
}

} // namespace compalgo
