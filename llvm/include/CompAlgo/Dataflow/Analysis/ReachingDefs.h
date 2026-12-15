//===- ReachingDefs.h - Reaching definitions, use-def chains ----*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Reaching definitions: which assignments to a variable may have produced
// the value a read sees. The second client of the dataflow framework
// (DataflowFramework.h): a forward "may" problem. Its output, use-def and
// def-use chains, is what compilers used before SSA, and the best way to
// see what SSA buys (layer 0, DefUse.h).
//
// 1. WHAT IS A REACHING DEFINITION?
// ---------------------------------
// A *definition* of a variable v is an instruction that assigns v. A
// definition d of v *reaches* a point p if some path from d to p does not
// assign v again on the way. "Some path" makes it a may problem.
//
// SSA has no such question: every value has exactly one definition. So the
// variables here are the ones before SSA construction: the allocas that
// clang -O0 emits for local variables, assigned by stores and read by
// loads. We take the allocas that layer 0's SSA construction could promote
// (SSAConstruction.h, section 2: isPromotableAlloca()), so a variable is
// only ever touched by plain loads and stores of it.
//
//   * A definition is a store to a variable.
//   * A use is a load from it.
//   * Each variable also has an *entry definition*: "uninitialized", at the
//     start of the function. If it reaches a load, the load may read a
//     variable that was never assigned on some path.
//
// 2. WHY COMPILERS CARE
// ---------------------
//   * Use-def chains (for each use, the definitions reaching it) and
//     def-use chains (for each definition, the uses it reaches) are how a
//     compiler without SSA links reads to writes. Constant propagation,
//     copy propagation and dead code elimination are all built on them.
//   * Uninitialized variables: an entry definition reaching a use. Clang's
//     -Wsometimes-uninitialized is a dataflow analysis of this kind
//     (clang/lib/Analysis/UninitializedValues.cpp).
//   * Loop-invariant code: a use inside a loop is invariant if all the
//     definitions reaching it are outside the loop (layer 5, LICM).
//   * After leaving SSA, in the backend: LLVM's ReachingDefAnalysis works
//     on machine instructions and physical registers, which are not SSA.
//
// 3. REACHING DEFINITIONS AS A DATAFLOW PROBLEM
// ---------------------------------------------
//   facts      one bit per definition: the entry definitions, then the
//              stores in function order (d0, d1, ...)
//   direction  forward
//   meet       union (may)
//   Gen(B)     the definitions in B that reach B's end: for each variable
//              B stores to, its last store in B ("downward-exposed")
//   Kill(B)    every definition of every variable B stores to: whatever
//              reached B for that variable is overwritten
//   boundary   In(entry) = the entry definitions
//
//   In(B)  = ∪ Out(P) over the predecessors P of B
//   Out(B) = Gen(B) ∪ (In(B) − Kill(B))
//
// (Textbooks often leave B's own definitions out of Kill(B). It makes no
// difference: Gen(B) is added back after Kill(B) is taken away.)
//
// 4. FROM BLOCK SETS TO CHAINS
// ----------------------------
// The framework gives the definitions reaching the *start* of each block.
// To find the ones reaching a load, walk the block forward from In(B):
//
//   current = In(B)
//   for each instruction I in B:
//     load of v:  use-def(I) = the definitions of v in current
//     store to v: remove all definitions of v from current; add I
//
// Def-use chains are the same lists read the other way round: d reaches
// load L iff d is in use-def(L).
//
// 5. WORKED EXAMPLE
// -----------------
//   int sum(int n) {          entry:  %s = alloca i32         d0: %s uninit.
//     int s = 0;                      %i = alloca i32         d1: %i uninit.
//     int i = 0;                      store i32 0, ptr %s     d2: %s = 0
//     while (i < n) {                 store i32 0, ptr %i     d3: %i = 0
//       s = s + i;            header: %i0 = load i32, ptr %i
//       i = i + 1;                    br (%i0 < %n), %body, %exit
//     }                       body:   %s1 = load i32, ptr %s
//     return s;                       %i1 = load i32, ptr %i
//   }                                 store (%s1 + %i1), ptr %s   d4: %s = ...
//                                     %i2 = load i32, ptr %i
//                                     store (%i2 + 1), ptr %i     d5: %i = ...
//                                     br %header
//                             exit:   %s2 = load i32, ptr %s
//                                     ret %s2
//
//   block   Gen        Kill                  In                Out
//   entry   {d2, d3}   all of d0 .. d5       {d0, d1}          {d2, d3}
//   header  {}         {}                    {d2, d3, d4, d5}  {d2, d3, d4, d5}
//   body    {d4, d5}   all of d0 .. d5       {d2, d3, d4, d5}  {d4, d5}
//   exit    {}         {}                    {d2, d3, d4, d5}  {d2, d3, d4, d5}
//
// Use-def chains:
//   %i0, %i1, %i2 (loads of %i): d3 d5   (before the loop, or the last trip)
//   %s1, %s2      (loads of %s): d2 d4
//
// The entry definitions d0 and d1 reach no load: both variables are
// assigned before any read.
//
// 6. THE CONTRAST WITH SSA
// ------------------------
//   * Several definitions reach %i0. SSA construction puts a phi exactly
//     there: `%i = phi [0, %entry], [%inc, %body]` in header merges d3 and
//     d5 into one new definition. In SSA every use has exactly ONE
//     reaching definition, so a use-def chain is a single pointer: the
//     operand itself.
//   * Chains can be big. With D definitions of v on different paths that
//     join, followed by U uses, there are D x U use-def links. SSA needs D
//     operands for one phi and U uses of it: D + U.
//   * Chains go stale: every change to the code may change which
//     definitions reach where. SSA def-use is kept up to date by the IR
//     itself (use lists, layer 0's DefUse.h).
// This is much of why modern compilers, LLVM included, work in SSA.
//
// 7. LIMITATIONS
// --------------
//   * Only promotable allocas. If an alloca's address escapes, a store
//     through some other pointer or a call might assign it: a *may*
//     definition that does not kill the others. Handling that needs alias
//     analysis; we skip such allocas.
//   * A definition assigns a whole variable: no struct fields or array
//     elements.
//   * The entry definition reaching a load means the variable may be
//     uninitialized on SOME path, not on all of them.
//   * Unreachable blocks are solved too; nothing reaches a block with no
//     predecessors, not even the entry definitions.
//
// References:
//   * A. Aho, M. Lam, R. Sethi, J. Ullman. Compilers: Principles,
//     Techniques, and Tools, 2nd ed., chapter 9.2.4.
//   * K. Cooper, L. Torczon. Engineering a Compiler, 2nd ed., chapter
//     9.2.4.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_DATAFLOW_ANALYSIS_REACHINGDEFS_H
#define COMPALGO_DATAFLOW_ANALYSIS_REACHINGDEFS_H

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/PassManager.h"

namespace llvm {
class AllocaInst;
class Function;
class LoadInst;
class StoreInst;
class raw_ostream;
} // namespace llvm

namespace compalgo {

/// One definition of a variable (section 1).
struct Definition {
  llvm::AllocaInst *Var = nullptr;
  /// The store, or null for the entry definition ("uninitialized").
  llvm::StoreInst *Store = nullptr;
};

/// The reaching definitions of a function, as use-def and def-use chains.
class ReachingDefs {
public:
  explicit ReachingDefs(llvm::Function &F);

  /// The variables: the promotable allocas of the entry block, in order.
  llvm::ArrayRef<llvm::AllocaInst *> variables() const { return Vars; }

  /// All definitions, numbered d0, d1, ...: one entry definition per
  /// variable (in the order of variables()), then the stores in function
  /// order.
  llvm::ArrayRef<Definition> definitions() const { return Defs; }

  /// The loads of variables, in function order.
  llvm::ArrayRef<llvm::LoadInst *> uses() const { return Loads; }

  /// Use-def chain: the numbers of the definitions reaching \p LI, in
  /// increasing order. Empty if \p LI is not a load of a variable.
  llvm::ArrayRef<unsigned> useDef(const llvm::LoadInst *LI) const;

  /// Def-use chain: the loads definition number \p D reaches, in function
  /// order.
  llvm::ArrayRef<llvm::LoadInst *> defUse(unsigned D) const {
    return DefUse[D];
  }

private:
  llvm::SmallVector<llvm::AllocaInst *, 8> Vars;
  llvm::SmallVector<Definition, 16> Defs;
  llvm::SmallVector<llvm::LoadInst *, 16> Loads;
  llvm::DenseMap<const llvm::LoadInst *, llvm::SmallVector<unsigned, 2>> UseDef;
  llvm::SmallVector<llvm::SmallVector<llvm::LoadInst *, 2>, 16> DefUse;
};

/// Computes reaching definitions with the dataflow framework. In builds with
/// assertions enabled, checks each use-def chain against a backward walk
/// from the load.
class ReachingDefsAnalysis
    : public llvm::AnalysisInfoMixin<ReachingDefsAnalysis> {
  friend llvm::AnalysisInfoMixin<ReachingDefsAnalysis>;
  static llvm::AnalysisKey Key;

public:
  using Result = ReachingDefs;
  Result run(llvm::Function &F, llvm::FunctionAnalysisManager &FAM);
};

/// Prints the definitions and both kinds of chains:
/// `opt -passes='print<reaching-defs>'`.
class ReachingDefsPrinterPass
    : public llvm::OptionalPassInfoMixin<ReachingDefsPrinterPass> {
  llvm::raw_ostream &OS;

public:
  explicit ReachingDefsPrinterPass(llvm::raw_ostream &OS) : OS(OS) {}
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_DATAFLOW_ANALYSIS_REACHINGDEFS_H
