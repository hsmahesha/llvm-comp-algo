//===- IterationSpace.h - Loop nests as integer polyhedra -------*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The iteration space of a loop nest as a set of integer points described
// by linear inequalities, and Fourier-Motzkin elimination, which turns the
// inequalities back into loop bounds. With the dependence vectors (layer
// 7) this is all the information unimodular transformations need
// (UnimodularTransform.h).
//
// 1. A LOOP NEST IS A SET OF INTEGER POINTS
// -----------------------------------------
//   for (i = 0; i < n; i++)
//     for (j = 0; j <= i; j++)        // j < i + 1
//       S(i, j);
//
// Each run of S is a point (i, j) of Z^2, the *iteration vector*. The
// points are those satisfying
//
//   i >= 0,  i <= n - 1,  j >= 0,  j <= i
//
// a triangle. In general each bound is *affine*: a constant, plus
// symbols (loop-invariant values like n), plus outer IVs times constants.
// So the iteration space is the set of integer points of a *polyhedron*
// (an intersection of half-spaces), written here as constraints
//
//   c_1 x_1 + ... + c_d x_d + (constant and symbols) >= 0
//
// one for each lower and each upper bound. The loops visit these points in
// *lexicographic order*: by i first, then by j. A transformation (next
// header) keeps the points and changes the order.
//
// 2. READING THE CONSTRAINTS FROM THE IR
// --------------------------------------
// For each loop of the nest, its IV phi (from the mini-SCEV, counting up
// by 1) gives
//
//   x >= Start               from the phi's value on entry
//   x <= Bound - 1           from the exit test, `leave when x == Bound`
//                            or `x >= Bound`
//
// Start and Bound are turned into affine forms of the outer IVs and the
// symbols (adds, subtracts, and multiplications by constants).
//
// 3. FOURIER-MOTZKIN ELIMINATION: CONSTRAINTS BACK TO LOOP BOUNDS
// ---------------------------------------------------------------
// To write loops over a polyhedron, the innermost variable needs bounds in
// terms of the outer ones only, the next one in terms of those outside it,
// and so on. Take the constraints that mention x_d, the innermost:
//
//   c x_d + R >= 0 with c > 0:   x_d >= -R / c   a lower bound, ceil
//   c x_d + R >= 0 with c < 0:   x_d <= R / -c   an upper bound, floor
//
// The loop over x_d runs from the max of the lower bounds to the min of the
// upper bounds. To go one level out, x_d is *eliminated*: there is a value
// of x_d exactly when every lower bound is at most every upper bound. For
// each pair, lower (c1 > 0, R1) and upper (c2 < 0, R2):
//
//   -R1 / c1 <= R2 / -c2   <=>   -c2 R1 + c1 R2 >= 0
//
// a new constraint without x_d. Repeat for x_{d-1}, ... What is left at the
// end mentions only symbols: it says when the nest runs at all.
//
//   Triangle above, eliminate j:  lower j >= 0, upper j <= i  =>  i >= 0
//   so i runs from 0 to n - 1, and j from 0 to i.
//
// Two caveats, both harmless for loop bounds:
//   * The pairs grow quadratically at each step, so the number of
//     constraints can explode; real tools drop redundant ones (here, only
//     exact duplicates and weaker copies of the same constraint).
//   * Elimination is exact over the reals, not the integers: an outer value
//     can pass while no *integer* inner value exists (the "real shadow").
//     The inner loop then simply runs zero times: the points visited are
//     still exactly the integer points. (The Omega test's "dark shadow" is
//     what makes it exact for deciding emptiness.)
//
// 4. THE DEPENDENCE VECTORS
// -------------------------
// The other half of the model: the distance (or direction) vector of every
// dependence between two accesses of the innermost loop, from Dependences.h.
// A transformation is legal if it keeps every one of them lexicographically
// positive (UnimodularTransform.h, section 3).
//
// 5. LIMITATIONS
// --------------
//   * Every loop of the nest: an IV phi counting up by 1, tested in the
//     header against a bound (== or >=); bounds and starts affine in the
//     outer IVs and symbols.
//   * Only exact duplicate and same-shape redundancy removal.
//
// References:
//   * A. Schrijver. Theory of Linear and Integer Programming, chapter 12
//     (Fourier-Motzkin elimination).
//   * C. Ancourt, F. Irigoin. Scanning Polyhedra with DO Loops. PPoPP 1991.
//   * W. Pugh. The Omega Test. Supercomputing 1991 (dark shadow).
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_UNIMODULAR_ANALYSIS_ITERATIONSPACE_H
#define COMPALGO_UNIMODULAR_ANALYSIS_ITERATIONSPACE_H

#include "CompAlgo/Dependence/Analysis/Dependences.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/PassManager.h"
#include <cstdint>
#include <string>
#include <vector>

namespace llvm {
class Function;
class PHINode;
class Value;
class raw_ostream;
} // namespace llvm

namespace compalgo {

class InductionVariables;
class NaturalLoops;
struct NaturalLoop;

/// Vars . x + Const + sum of Coeff * Symbol: an affine form of the nest's
/// IVs x and the loop-invariant symbols.
struct AffineForm {
  llvm::SmallVector<int64_t, 4> Vars;
  int64_t Const = 0;
  llvm::MapVector<llvm::Value *, int64_t> Symbols;

  explicit AffineForm(unsigned Depth = 0) : Vars(Depth, 0) {}
  AffineForm &add(const AffineForm &O, int64_t Scale = 1);
  bool hasVars() const;
  bool sameNonConstant(const AffineForm &O) const;
  bool operator==(const AffineForm &O) const {
    return sameNonConstant(O) && Const == O.Const;
  }
  /// Prints e.g. "%i - %j + %n - 1"; \p Names are the IVs' names.
  void print(llvm::raw_ostream &OS, llvm::ArrayRef<std::string> Names) const;
};

/// One bound of a loop (section 3): ceil(Expr / Divisor) for a lower bound,
/// floor(Expr / Divisor) for an upper one. Expr uses only outer IVs.
struct Bound {
  AffineForm Expr;
  int64_t Divisor = 1;
};

/// The bounds of each loop of a nest, outermost first, and the conditions
/// on symbols alone (section 3).
struct LoopBounds {
  llvm::SmallVector<llvm::SmallVector<Bound, 2>, 4> Lower, Upper;
  std::vector<AffineForm> Conditions;
};

/// Section 3: the bounds of x_1..x_Depth for the constraints `C >= 0`.
LoopBounds fourierMotzkin(std::vector<AffineForm> Constraints, unsigned Depth);

/// A perfect or imperfect nest ending at an innermost loop (section 2).
struct LoopNest {
  /// Outermost first.
  llvm::SmallVector<const NaturalLoop *, 4> Loops;
  llvm::SmallVector<llvm::PHINode *, 4> IVs;
  llvm::SmallVector<std::string, 4> Names; // The IVs' names, for printing.
  /// Section 1: every point x of the nest has C(x) >= 0 for each C.
  std::vector<AffineForm> Constraints;
  /// Section 4: the vectors of the dependences inside the innermost loop.
  std::vector<llvm::SmallVector<DirectionEntry, 4>> DependenceVectors;
};

/// The nests of a function, one per innermost loop whose loops all have
/// affine bounds.
class IterationSpaces {
public:
  IterationSpaces(llvm::Function &F, const NaturalLoops &NL,
                  const InductionVariables &IV, const Dependences &Deps);

  llvm::ArrayRef<LoopNest> nests() const { return Nests; }
  /// The nest whose innermost loop is \p Innermost, or null.
  const LoopNest *nestOf(const NaturalLoop &Innermost) const;

  void print(llvm::raw_ostream &OS) const;

private:
  std::vector<LoopNest> Nests;
  /// Innermost loops that are not affine nests, and why (for printing).
  std::vector<std::pair<const NaturalLoop *, std::string>> Rejected;
};

class IterationSpaceAnalysis
    : public llvm::AnalysisInfoMixin<IterationSpaceAnalysis> {
  friend llvm::AnalysisInfoMixin<IterationSpaceAnalysis>;
  static llvm::AnalysisKey Key;

public:
  using Result = IterationSpaces;
  Result run(llvm::Function &F, llvm::FunctionAnalysisManager &FAM);
};

/// Prints each nest's constraints, its Fourier-Motzkin bounds and its
/// dependence vectors: `opt -passes='print<iteration-space>'`.
class IterationSpacePrinterPass
    : public llvm::OptionalPassInfoMixin<IterationSpacePrinterPass> {
  llvm::raw_ostream &OS;

public:
  explicit IterationSpacePrinterPass(llvm::raw_ostream &OS) : OS(OS) {}
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_UNIMODULAR_ANALYSIS_ITERATIONSPACE_H
