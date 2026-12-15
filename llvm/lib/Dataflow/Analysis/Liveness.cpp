//===- Liveness.cpp - Live SSA values by backward dataflow ----------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Liveness as a client of the dataflow framework. The explanation, with a
// worked example, is in include/CompAlgo/Dataflow/Analysis/Liveness.h; the
// section numbers below refer to it.
//
// LivenessPrinterPass prints the live-in and live-out values of every
// block, in function order; this is what the lit tests check:
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes='print<liveness>' \
//         -disable-output test.ll
//   Liveness for function 'worked_example':
//     %entry
//       live-in:  %n
//       live-out: %n
//     %loop
//       live-in:  %n
//       live-out: %n %i %sum
//     ...
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Dataflow/Analysis/Liveness.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/Support/raw_ostream.h"

using namespace llvm;

namespace compalgo {

Liveness::Liveness(Function &F) {
  // Number the facts: one per SSA value (section 3). Arguments are defined
  // before the entry block, so no block kills them.
  for (Argument &A : F.args())
    Values.push_back(&A);
  for (BasicBlock &BB : F)
    for (Instruction &I : BB)
      if (!I.getType()->isVoidTy())
        Values.push_back(&I);
  for (unsigned N = 0, E = Values.size(); N != E; ++N)
    Index[Values[N]] = N;

  DataflowProblem P;
  P.Direction = DataflowDirection::Backward;
  P.Meet = MeetOperator::Union;
  P.NumFacts = Values.size();
  P.Boundary = BitVector(P.NumFacts); // Nothing is live after a return.

  for (BasicBlock &BB : F) {
    BitVector Gen(P.NumFacts), Kill(P.NumFacts);
    for (Instruction &I : BB) {
      if (auto *Phi = dyn_cast<PHINode>(&I)) {
        // Section 4: each operand is read on its incoming edge.
        for (unsigned K = 0, E = Phi->getNumIncomingValues(); K != E; ++K) {
          auto It = Index.find(Phi->getIncomingValue(K));
          if (It == Index.end())
            continue; // A constant, not a tracked value.
          BitVector &Edge = P.EdgeGen[{Phi->getIncomingBlock(K), &BB}];
          Edge.resize(P.NumFacts);
          Edge.set(It->second);
        }
      } else {
        // An upward-exposed use: read before this block defines it.
        for (Value *Op : I.operands()) {
          auto It = Index.find(Op);
          if (It != Index.end() && !Kill.test(It->second))
            Gen.set(It->second);
        }
      }
      // The definition comes after the operands are read, so an
      // instruction that reads itself (allowed in unreachable code) counts
      // as a use first.
      auto It = Index.find(&I);
      if (It != Index.end())
        Kill.set(It->second);
    }
    P.Gen[&BB] = std::move(Gen);
    P.Kill[&BB] = std::move(Kill);
  }

  Result = solveDataflow(F, P);
}

bool Liveness::isLiveIn(const Value *V, const BasicBlock *BB) const {
  auto It = Index.find(V);
  return It != Index.end() && Result.In.at(BB).test(It->second);
}

bool Liveness::isLiveOut(const Value *V, const BasicBlock *BB) const {
  auto It = Index.find(V);
  return It != Index.end() && Result.Out.at(BB).test(It->second);
}

/// The values whose bits are set in \p Bits.
static SmallVector<Value *, 8> toValues(const BitVector &Bits,
                                        ArrayRef<Value *> Values) {
  SmallVector<Value *, 8> Result;
  for (unsigned N : Bits.set_bits())
    Result.push_back(Values[N]);
  return Result;
}

SmallVector<Value *, 8> Liveness::liveIn(const BasicBlock *BB) const {
  return toValues(Result.In.at(BB), Values);
}

SmallVector<Value *, 8> Liveness::liveOut(const BasicBlock *BB) const {
  return toValues(Result.Out.at(BB), Values);
}

AnalysisKey LivenessAnalysis::Key;

#ifndef NDEBUG
/// Self-check, run on every test in builds with assertions enabled, so a bug
/// shows up as an assertion failure even if a test's expected output was
/// written wrongly.
///
/// Recomputes liveness one value at a time (section 6): from each use, walk
/// the CFG backward until the definition. Every block reached is live-in,
/// and every predecessor of a live-in block is live-out.
static void verify(const Liveness &Ours, Function &F) {
  for (Value *V : Ours.values()) {
    auto *Def = dyn_cast<Instruction>(V);
    BasicBlock *DefBB = Def ? Def->getParent() : nullptr; // Null: argument.

    DenseSet<const BasicBlock *> LiveIn, LiveOut;
    SmallVector<BasicBlock *, 8> Worklist; // Blocks where V is live-in.
    for (Use &U : V->uses()) {
      auto *User = cast<Instruction>(U.getUser());
      if (auto *Phi = dyn_cast<PHINode>(User)) {
        // Read at the end of the incoming block (section 4).
        BasicBlock *Pred = Phi->getIncomingBlock(U);
        LiveOut.insert(Pred);
        if (Pred != DefBB)
          Worklist.push_back(Pred);
      } else if (User->getParent() != DefBB || !Def->comesBefore(User)) {
        // Not preceded by the definition in its block.
        Worklist.push_back(User->getParent());
      }
    }
    while (!Worklist.empty()) {
      BasicBlock *BB = Worklist.pop_back_val();
      if (!LiveIn.insert(BB).second)
        continue;
      for (BasicBlock *Pred : predecessors(BB)) {
        LiveOut.insert(Pred);
        if (Pred != DefBB)
          Worklist.push_back(Pred);
      }
    }

    for (BasicBlock &BB : F) {
      assert(Ours.isLiveIn(V, &BB) == LiveIn.contains(&BB) &&
             "live-in differs from the one-value-at-a-time walk");
      assert(Ours.isLiveOut(V, &BB) == LiveOut.contains(&BB) &&
             "live-out differs from the one-value-at-a-time walk");
    }
  }
}
#endif

Liveness LivenessAnalysis::run(Function &F, FunctionAnalysisManager &) {
  Liveness L(F);
#ifndef NDEBUG
  verify(L, F);
#endif
  return L;
}

/// Prints a list of values as ` %a %b`, or ` none` if it is empty.
static void printValues(raw_ostream &OS, ArrayRef<Value *> Values) {
  if (Values.empty())
    OS << " none";
  for (Value *V : Values) {
    OS << ' ';
    V->printAsOperand(OS, /*PrintType=*/false);
  }
}

PreservedAnalyses LivenessPrinterPass::run(Function &F,
                                           FunctionAnalysisManager &FAM) {
  // A declaration has no body, hence no CFG.
  if (F.isDeclaration())
    return PreservedAnalyses::all();

  auto &L = FAM.getResult<LivenessAnalysis>(F);
  OS << "Liveness for function '" << F.getName() << "':\n";
  for (BasicBlock &BB : F) {
    OS << "  ";
    BB.printAsOperand(OS, /*PrintType=*/false);
    OS << "\n    live-in: ";
    printValues(OS, L.liveIn(&BB));
    OS << "\n    live-out:";
    printValues(OS, L.liveOut(&BB));
    OS << '\n';
  }

  // Printing changes nothing in the IR.
  return PreservedAnalyses::all();
}

} // namespace compalgo
