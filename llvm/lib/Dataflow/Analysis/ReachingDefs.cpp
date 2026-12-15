//===- ReachingDefs.cpp - Reaching definitions, use-def chains ------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Reaching definitions as a client of the dataflow framework. The
// explanation, with a worked example, is in
// include/CompAlgo/Dataflow/Analysis/ReachingDefs.h; the section numbers
// below refer to it.
//
// ReachingDefsPrinterPass prints the numbered definitions, then the use-def
// chain of every load and the def-use chain of every definition; this is
// what the lit tests check:
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes='print<reaching-defs>' \
//         -disable-output test.ll
//   Reaching definitions for function 'worked_example':
//     definitions:
//       d0: %s uninitialized
//       d2: %s = 0 in %entry
//       ...
//     use-def:
//       %i0 = load %i in %header: d3 d5
//       ...
//     def-use:
//       d0: none
//       d2: %s1 %s2
//       ...
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Dataflow/Analysis/ReachingDefs.h"
#include "CompAlgo/Dataflow/Analysis/DataflowFramework.h"
#include "CompAlgo/Foundations/Transforms/SSAConstruction.h"
#include "llvm/ADT/BitVector.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/Support/raw_ostream.h"

using namespace llvm;

namespace compalgo {

/// The variable \p I loads from or stores to, or null.
static AllocaInst *variableOf(Instruction &I,
                              const DenseMap<AllocaInst *, unsigned> &VarIdx) {
  Value *Ptr = nullptr;
  if (auto *LI = dyn_cast<LoadInst>(&I))
    Ptr = LI->getPointerOperand();
  else if (auto *SI = dyn_cast<StoreInst>(&I))
    Ptr = SI->getPointerOperand();
  auto *AI = dyn_cast_or_null<AllocaInst>(Ptr);
  return AI && VarIdx.count(AI) ? AI : nullptr;
}

ReachingDefs::ReachingDefs(Function &F) {
  // The variables, and their entry definitions d0, d1, ... (section 1).
  DenseMap<AllocaInst *, unsigned> VarIdx;
  for (Instruction &I : F.getEntryBlock())
    if (auto *AI = dyn_cast<AllocaInst>(&I))
      if (isPromotableAlloca(AI)) {
        VarIdx[AI] = Vars.size();
        Vars.push_back(AI);
        Defs.push_back({AI, nullptr});
      }

  // Then the stores, in function order; remember the number of each.
  DenseMap<const StoreInst *, unsigned> DefIdx;
  for (BasicBlock &BB : F)
    for (Instruction &I : BB)
      if (AllocaInst *Var = variableOf(I, VarIdx)) {
        if (auto *SI = dyn_cast<StoreInst>(&I)) {
          DefIdx[SI] = Defs.size();
          Defs.push_back({Var, SI});
        } else {
          Loads.push_back(cast<LoadInst>(&I));
        }
      }

  // DefsOf[v]: one bit for each definition of variable number v.
  const unsigned NumDefs = Defs.size();
  SmallVector<BitVector, 8> DefsOf(Vars.size(), BitVector(NumDefs));
  for (unsigned D = 0; D != NumDefs; ++D)
    DefsOf[VarIdx[Defs[D].Var]].set(D);

  // Section 3: the dataflow problem.
  DataflowProblem P;
  P.Direction = DataflowDirection::Forward;
  P.Meet = MeetOperator::Union;
  P.NumFacts = NumDefs;
  P.Boundary = BitVector(NumDefs);
  for (unsigned V = 0, E = Vars.size(); V != E; ++V)
    P.Boundary.set(V); // The entry definitions come first.

  for (BasicBlock &BB : F) {
    BitVector Gen(NumDefs), Kill(NumDefs);
    for (Instruction &I : BB) {
      auto *SI = dyn_cast<StoreInst>(&I);
      AllocaInst *Var = SI ? variableOf(I, VarIdx) : nullptr;
      if (!Var)
        continue;
      // This store replaces every earlier definition of Var: those reaching
      // the block (Kill) and an earlier store in the block (Gen).
      const BitVector &All = DefsOf[VarIdx[Var]];
      Kill |= All;
      Gen.reset(All);
      Gen.set(DefIdx[SI]);
    }
    P.Gen[&BB] = std::move(Gen);
    P.Kill[&BB] = std::move(Kill);
  }

  DataflowResult R = solveDataflow(F, P);

  // Section 4: walk each block forward from In(B) to build the chains.
  // Blocks and loads go in function order, so the def-use lists do too.
  DefUse.resize(NumDefs);
  for (BasicBlock &BB : F) {
    BitVector Current = R.In[&BB];
    for (Instruction &I : BB) {
      AllocaInst *Var = variableOf(I, VarIdx);
      if (!Var)
        continue;
      const BitVector &All = DefsOf[VarIdx[Var]];
      if (auto *SI = dyn_cast<StoreInst>(&I)) {
        Current.reset(All);
        Current.set(DefIdx[SI]);
        continue;
      }
      auto *LI = cast<LoadInst>(&I);
      BitVector Reaching = Current;
      Reaching &= All; // Only the definitions of this load's variable.
      SmallVector<unsigned, 2> &Chain = UseDef[LI];
      for (unsigned D : Reaching.set_bits()) {
        Chain.push_back(D);
        DefUse[D].push_back(LI);
      }
    }
  }
}

ArrayRef<unsigned> ReachingDefs::useDef(const LoadInst *LI) const {
  auto It = UseDef.find(LI);
  if (It == UseDef.end())
    return {};
  return It->second;
}

AnalysisKey ReachingDefsAnalysis::Key;

#ifndef NDEBUG
/// Self-check, run on every test in builds with assertions enabled, so a bug
/// shows up as an assertion failure even if a test's expected output was
/// written wrongly.
///
/// Recomputes each use-def chain one load at a time: walk backward from the
/// load; on every path, the first store to its variable is a reaching
/// definition and ends that path. A path that gets back to the start of
/// the entry block finds the entry definition.
static void verify(const ReachingDefs &Ours, Function &F) {
  ArrayRef<Definition> Defs = Ours.definitions();
  DenseMap<const Instruction *, unsigned> DefIdx; // Store or alloca -> number.
  for (unsigned D = 0, E = Defs.size(); D != E; ++D)
    DefIdx[Defs[D].Store ? static_cast<Instruction *>(Defs[D].Store)
                         : Defs[D].Var] = D;

  for (LoadInst *LI : Ours.uses()) {
    Value *Var = LI->getPointerOperand();
    DenseSet<unsigned> Found;

    // The last store to Var in BB before the instruction End (or in all of
    // BB if End is null), or null.
    auto LastStore = [&](BasicBlock *BB, Instruction *End) -> StoreInst * {
      StoreInst *Last = nullptr;
      for (Instruction &I : *BB) {
        if (&I == End)
          break;
        if (auto *SI = dyn_cast<StoreInst>(&I))
          if (SI->getPointerOperand() == Var)
            Last = SI;
      }
      return Last;
    };

    // Blocks whose end the walk has reached.
    SmallVector<BasicBlock *, 8> Worklist;
    DenseSet<BasicBlock *> Visited;
    auto ReachStartOf = [&](BasicBlock *BB) {
      if (BB == &F.getEntryBlock())
        Found.insert(DefIdx.at(cast<AllocaInst>(Var)));
      for (BasicBlock *Pred : predecessors(BB))
        Worklist.push_back(Pred);
    };

    BasicBlock *LoadBB = LI->getParent();
    if (StoreInst *SI = LastStore(LoadBB, LI))
      Found.insert(DefIdx.at(SI));
    else
      ReachStartOf(LoadBB);
    while (!Worklist.empty()) {
      BasicBlock *BB = Worklist.pop_back_val();
      if (!Visited.insert(BB).second)
        continue;
      if (StoreInst *SI = LastStore(BB, nullptr))
        Found.insert(DefIdx.at(SI));
      else
        ReachStartOf(BB);
    }

    ArrayRef<unsigned> Chain = Ours.useDef(LI);
    assert(Chain.size() == Found.size() &&
           "use-def chain differs from the backward walk");
    for (unsigned D : Chain)
      assert(Found.contains(D) &&
             "use-def chain differs from the backward walk");
  }
}
#endif

ReachingDefs ReachingDefsAnalysis::run(Function &F, FunctionAnalysisManager &) {
  ReachingDefs RD(F);
#ifndef NDEBUG
  verify(RD, F);
#endif
  return RD;
}

PreservedAnalyses ReachingDefsPrinterPass::run(Function &F,
                                               FunctionAnalysisManager &FAM) {
  // A declaration has no body, hence no CFG.
  if (F.isDeclaration())
    return PreservedAnalyses::all();

  auto &RD = FAM.getResult<ReachingDefsAnalysis>(F);
  auto Name = [&](Value *V) { V->printAsOperand(OS, /*PrintType=*/false); };

  OS << "Reaching definitions for function '" << F.getName() << "':\n";
  if (RD.variables().empty()) {
    OS << "  no variables\n";
    return PreservedAnalyses::all();
  }

  // Each definition as an assignment: "d2: %s = 0 in %entry".
  OS << "  definitions:\n";
  ArrayRef<Definition> Defs = RD.definitions();
  for (unsigned D = 0, E = Defs.size(); D != E; ++D) {
    OS << "    d" << D << ": ";
    Name(Defs[D].Var);
    if (!Defs[D].Store) {
      OS << " uninitialized\n";
      continue;
    }
    OS << " = ";
    Name(Defs[D].Store->getValueOperand());
    OS << " in ";
    Name(Defs[D].Store->getParent());
    OS << '\n';
  }

  // Each load as "%v = load %x in %bb: d1 d2".
  OS << "  use-def:\n";
  if (RD.uses().empty())
    OS << "    no loads\n";
  for (LoadInst *LI : RD.uses()) {
    OS << "    ";
    Name(LI);
    OS << " = load ";
    Name(LI->getPointerOperand());
    OS << " in ";
    Name(LI->getParent());
    OS << ':';
    if (RD.useDef(LI).empty())
      OS << " none";
    for (unsigned D : RD.useDef(LI))
      OS << " d" << D;
    OS << '\n';
  }

  OS << "  def-use:\n";
  for (unsigned D = 0, E = Defs.size(); D != E; ++D) {
    OS << "    d" << D << ':';
    if (RD.defUse(D).empty())
      OS << " none";
    for (LoadInst *LI : RD.defUse(D)) {
      OS << ' ';
      Name(LI);
    }
    OS << '\n';
  }

  // Printing changes nothing in the IR.
  return PreservedAnalyses::all();
}

} // namespace compalgo
