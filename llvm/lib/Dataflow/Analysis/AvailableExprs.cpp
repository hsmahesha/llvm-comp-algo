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
#include "CompAlgo/Foundations/Transforms/SSAConstruction.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/InstrTypes.h"
#include "llvm/IR/Instructions.h"
#include "llvm/Support/raw_ostream.h"
#include <map>
#include <tuple>
#include <vector>

using namespace llvm;

namespace compalgo {

/// The variable (promotable alloca) \p I loads from, or null.
static const AllocaInst *loadedVariable(const Instruction *I) {
  auto *LI = dyn_cast<LoadInst>(I);
  auto *AI = LI ? dyn_cast<AllocaInst>(LI->getPointerOperand()) : nullptr;
  return AI && isPromotableAlloca(AI) ? AI : nullptr;
}

/// The variable \p I stores to, or null.
static const AllocaInst *storedVariable(const Instruction *I) {
  auto *SI = dyn_cast<StoreInst>(I);
  auto *AI = SI ? dyn_cast<AllocaInst>(SI->getPointerOperand()) : nullptr;
  return AI && isPromotableAlloca(AI) ? AI : nullptr;
}

/// Section 4: is \p I an expression?
static bool isExpression(const Instruction *I) {
  return isa<BinaryOperator>(I) || isa<CmpInst>(I) || isa<CastInst>(I) ||
         loadedVariable(I);
}

/// Section 4: what makes two expressions the same. Opcode, predicate (0 if
/// not a compare), result type, and the operands in order. A std::map key
/// so that equal expressions find each other.
using ExprKey = std::tuple<unsigned, unsigned, Type *, std::vector<Value *>>;

static ExprKey keyOf(const Instruction *I) {
  unsigned Pred = 0;
  if (auto *Cmp = dyn_cast<CmpInst>(I))
    Pred = Cmp->getPredicate();
  return {I->getOpcode(), Pred, I->getType(),
          std::vector<Value *>(I->op_begin(), I->op_end())};
}

AvailableExprs::AvailableExprs(Function &F) {
  // Number the expressions in the order they first appear; every later
  // instruction with the same key gets the same number.
  std::map<ExprKey, unsigned> Numbers;
  for (BasicBlock &BB : F)
    for (Instruction &I : BB) {
      if (!isExpression(&I))
        continue;
      auto [It, Inserted] = Numbers.insert({keyOf(&I), Exprs.size()});
      if (Inserted)
        Exprs.push_back(&I);
      ExprOf[&I] = It->second;
    }
  const unsigned NumExprs = Exprs.size();

  // The load expression of each variable (section 3: what a store kills).
  // A promotable alloca is loaded with one type only, so there is at most
  // one.
  DenseMap<const AllocaInst *, unsigned> LoadExprOf;
  for (unsigned E = 0; E != NumExprs; ++E)
    if (const AllocaInst *Var = loadedVariable(Exprs[E]))
      LoadExprOf[Var] = E;

  // Section 5: the dataflow problem.
  DataflowProblem P;
  P.Direction = DataflowDirection::Forward;
  P.Meet = MeetOperator::Intersection; // Sets start full (the framework).
  P.NumFacts = NumExprs;
  P.Boundary = BitVector(NumExprs); // Nothing computed before the entry.

  for (BasicBlock &BB : F) {
    BitVector Gen(NumExprs), Kill(NumExprs);
    for (Instruction &I : BB) {
      if (isExpression(&I)) {
        Gen.set(ExprOf[&I]);
      } else if (const AllocaInst *Var = storedVariable(&I)) {
        // The only kill on SSA: a store makes earlier loads of its
        // variable stale, whether computed before B or earlier in B.
        auto It = LoadExprOf.find(Var);
        if (It != LoadExprOf.end()) {
          Kill.set(It->second);
          Gen.reset(It->second);
        }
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
      if (isExpression(&I)) {
        unsigned E = ExprOf[&I];
        if (Current.test(E))
          Redundant.push_back(&I);
        Current.set(E);
      } else if (const AllocaInst *Var = storedVariable(&I)) {
        auto It = LoadExprOf.find(Var);
        if (It != LoadExprOf.end())
          Current.reset(It->second);
      }
    }
  }
}

int AvailableExprs::expressionOf(const Instruction *I) const {
  auto It = ExprOf.find(I);
  return It == ExprOf.end() ? -1 : static_cast<int>(It->second);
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
  // What instruction I does to expression E: +1 computes it, -1 kills it,
  // 0 neither.
  auto Effect = [&](Instruction &I, unsigned E) {
    if (Ours.expressionOf(&I) == static_cast<int>(E))
      return 1;
    const AllocaInst *Var = storedVariable(&I);
    if (Var && loadedVariable(Ours.expressions()[E]) == Var)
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
  // Is E available just before End in BB (at BB's end if End is null)?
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
    for (unsigned E = 0, N = Ours.expressions().size(); E != N; ++E)
      assert(IsAvailable(&BB, First, E) == Ours.availableIn(&BB).test(E) &&
             "available-in differs from the walk over the paths");
    // ...and each instruction's redundancy.
    for (Instruction &I : BB) {
      int E = Ours.expressionOf(&I);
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

/// Prints the expression computed by \p I: "add %a, %b", "icmp slt %i, %n",
/// "zext %a to i64", "load %x".
static void printExpression(raw_ostream &OS, const Instruction *I) {
  OS << I->getOpcodeName();
  if (auto *Cmp = dyn_cast<CmpInst>(I))
    OS << ' ' << CmpInst::getPredicateName(Cmp->getPredicate());
  for (unsigned K = 0, N = I->getNumOperands(); K != N; ++K) {
    OS << (K ? ", " : " ");
    I->getOperand(K)->printAsOperand(OS, /*PrintType=*/false);
  }
  if (isa<CastInst>(I))
    OS << " to " << *I->getType();
}

PreservedAnalyses AvailableExprsPrinterPass::run(Function &F,
                                                 FunctionAnalysisManager &FAM) {
  // A declaration has no body, hence no CFG.
  if (F.isDeclaration())
    return PreservedAnalyses::all();

  auto &AE = FAM.getResult<AvailableExprsAnalysis>(F);
  OS << "Available expressions for function '" << F.getName() << "':\n";
  if (AE.expressions().empty()) {
    OS << "  no expressions\n";
    return PreservedAnalyses::all();
  }

  OS << "  expressions:\n";
  for (unsigned E = 0, N = AE.expressions().size(); E != N; ++E) {
    OS << "    e" << E << ": ";
    printExpression(OS, AE.expressions()[E]);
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
    OS << ": e" << AE.expressionOf(I) << '\n';
  }

  // Printing changes nothing in the IR.
  return PreservedAnalyses::all();
}

} // namespace compalgo
