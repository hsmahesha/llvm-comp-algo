//===- Dependences.h - Data dependences between memory accesses -*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Data dependence analysis for array accesses in loops, from first
// principles: the questions LLVM's DependenceAnalysis (`print<da>`) answers,
// for the simplest and most common subscripts. Loop interchange,
// distribution and fusion (the rest of layer 7) and vectorization (layer 8)
// are legal only if they respect these dependences.
//
// 1. WHAT A DEPENDENCE IS
// -----------------------
// Two memory accesses *depend* on each other if they may touch the same
// location and at least one of them writes it. Then their order matters:
// a transformation may not swap them. The one that runs first is the
// *source*, the other the *sink*. There are three kinds:
//
//   flow   (read after write, RAW)    store A[i]  ...then...  load A[i]
//   anti   (write after read, WAR)    load A[i]   ...then...  store A[i]
//   output (write after write, WAW)   store A[i]  ...then...  store A[i]
//
// (Two reads, the *input* dependence, never stop a reordering; it is not
// reported.) Only flow dependences carry values. Anti and output
// dependences come from reusing a location; renaming removes them (in
// SSA, scalars have none: that is why only memory is analyzed here).
//
// 2. ITERATIONS, DISTANCES AND DIRECTIONS
// ---------------------------------------
// In a loop, one instruction runs many times. Number the iterations of
// each loop k = 0, 1, 2, ...; an *instance* of an access is the access on
// one iteration vector (k_1, ..., k_n) of its n enclosing loops, outermost
// first.
//
//   for (i = 0; i < 100; i++)
//     A[i + 1] = A[i] + 1;       // S: store A[i+1]    L: load A[i]
//
// The store on iteration k writes A[k + 1]; the load on iteration k + 1
// reads it. So there is a flow dependence from the store to the load with
// *distance* 1: the sink runs 1 iteration after the source. For a loop
// nest the distance is a vector, one entry per common loop:
//
//   distance = (sink iteration vector) - (source iteration vector)
//
// When the distance is not one number, the *direction* says what is
// known: '<' (sink in a later iteration), '=' (same iteration), '>'
// (earlier) or '*' (any). A source must run before its sink, so the first
// entry that is not '=' is always '<': the vector is *lexicographically
// positive*.
//
//   * The level of that first '<' is the loop that *carries* the
//     dependence: here level 1, the i loop. Running that loop's
//     iterations in parallel, or in another order, would break it.
//   * If all entries are '=', the dependence is *loop independent*: it
//     happens within one iteration, and the source comes first in the body.
//
// Interchange looks at whole vectors: swapping two loops swaps their
// entries, and is illegal if a vector would then start with '>'.
//
// 3. SUBSCRIPTS AND THE DEPENDENCE EQUATION
// -----------------------------------------
// An array access is a base pointer and a list of subscripts, read from
// the getelementptr:
//
//   %p = getelementptr [100 x [100 x i32]], ptr %A, i64 0, i64 %i, i64 %j
//                                                    \_____________________/
//                                                    subscripts (0, %i, %j)
//
// Each subscript is turned into an *affine* function of the iteration
// numbers: c + a_1 k_1 + ... + a_n k_n. The basic induction variables
// come from the mini-SCEV (layer 5): %i = {S, +, T} is S + T k. Adds,
// subtracts, shifts and multiplications by constants are folded on top.
// Values from outside the loops, like %n, stay as symbols.
//
// Accesses X (iteration vector k) and Y (iteration vector k') touch the
// same element if every subscript pair is equal:
//
//   f(k) = g(k')     the dependence equation, one per subscript
//
// Each subscript is tested on its own; every test either proves the
// accesses *independent* or narrows the distance at some level. The
// results are intersected (two subscripts that need different distances
// at one level prove independence too). Testing subscripts one at a time
// assumes each index stays within its dimension, as in C and Fortran
// arrays (and as DependenceAnalysis does).
//
// 4. THE TESTS
// ------------
// A subscript pair is classified by the loops whose iteration numbers
// appear in it, on either side:
//
// ZIV, zero index variables:   A[5] vs A[7]
//   Both sides are constants (or the same symbols): they are equal or
//   not. Not equal proves independence.
//
// Strong SIV, single index variable, same coefficient:  A[a k + c1] vs
//                                                       A[a k' + c2]
//   a k + c1 = a k' + c2  gives  d = k' - k = (c1 - c2) / a.
//   If a does not divide c1 - c2, they are independent. If the trip count
//   is known and |d| is larger than it, the dependence cannot happen
//   within the loop: independent. Otherwise the distance is d. This one
//   test covers most real loops.
//
// Weak-zero SIV, one coefficient is 0:   A[a k + c1] vs A[c2]
//   Only iteration k = (c2 - c1) / a touches A[c2]. If that is not a
//   whole number, or outside the loop's iterations, they are independent.
//   Otherwise the direction is '*'. (Knowing that the iteration is the
//   first or the last is how LLVM decides to *peel* it, which removes the
//   dependence.)
//
// GCD test, for everything else (several loops, or different coefficients):
//   a_1 k_1 + ... - b_1 k'_1 - ... = c2 - c1 has an integer solution only
//   if gcd(a_1, ..., b_1, ...) divides c2 - c1. Example: A[2i] vs A[2i+1]:
//   gcd 2 does not divide 1, the even and odd elements never meet. The
//   test ignores loop bounds, so it is weak, but it costs almost nothing.
//
// Named only, as next steps: weak-crossing SIV (A[i] vs A[n - i]), exact
// SIV (any two coefficients, by the extended Euclid algorithm), the
// Banerjee inequalities (bounds on a_1 k_1 + ... over the iteration
// space), the Omega test (exact integer programming, Pugh 1991), and
// delinearization (recovering A[i][j] from A[i*m + j]). LLVM's
// DependenceAnalysis has most of them.
//
// 5. FROM A RESULT TO DEPENDENCES
// -------------------------------
// The tests give, for X and Y in program order, one entry per common
// loop: a distance d (so '<' if d > 0, '=' if 0, '>' if d < 0) or '*'.
// A '*' before the first decided entry means "both orders happen", so it
// is split, outermost first, into '<', '=' and '>':
//
//   (*, 1)  ->  (<, 1)   (=, 1)   (>, 1)
//
// Each vector then becomes one dependence:
//   * first non-'=' entry is '<': X is the source, Y the sink;
//   * it is '>': Y is the source; the vector is negated: (>, 1) -> (<, -1);
//   * all '=': loop independent; X (earlier in the body) is the source.
// The kind follows from the source and the sink: store then load is flow,
// load then store anti, two stores output. An access paired with itself
// (a store) keeps only its '<' vectors: the rest are the same dependences
// again, or the same instance.
//
// 6. ALIASING
// -----------
// The subscript tests apply only to two accesses of the same base pointer
// with the same array type. Otherwise:
//   * two different *identified objects* (allocas, globals, noalias
//     arguments) never overlap: independent;
//   * two pointers whose points-to sets do not intersect never overlap
//     either (PointsTo.h, layer 6), when that module analysis was computed
//     first: `-passes='require<points-to>,function(print<dependence>)'`.
//     This is how two arguments of an internal function are told apart;
//   * anything else may overlap: the dependence is *confused* (LLVM's word):
//     all entries '*'.
// LLVM's DependenceAnalysis asks its alias analyses the same question.
//
// 7. WHAT IS CHECKED
// ------------------
// In builds with assertions enabled, every distance found here is
// compared with LLVM's DependenceAnalysis, when that also finds a constant
// distance at the same level for the same pair.
// `-debug-only=dependence` shows each distance that was compared.
//
// 8. LIMITATIONS
// --------------
//   * Only simple (not volatile or atomic) loads and stores inside loops;
//     calls and other memory operations are not looked at.
//   * Loops need basic IVs with constant steps (the mini-SCEV's limits).
//   * Arithmetic in 64 bits, as if nothing wraps.
//   * Fixed-size arrays only (no delinearization), as in section 3.
//
// 9. TWO LOOPS AS ONE (FOR FUSION)
// --------------------------------
// Loop fusion (DistributionFusion.h) asks: if two adjacent loops with the
// same iteration count were one loop, which dependences would there be?
// The analysis can answer without fusing anything: given the two loops,
// it treats the second loop's iteration number as the first one's, so
// accesses of both loops have that loop in common and are tested as above.
//
// References:
//   * R. Allen, K. Kennedy. Optimizing Compilers for Modern Architectures,
//     chapters 2 and 3.
//   * G. Goff, K. Kennedy, C.-W. Tseng. Practical Dependence Testing.
//     PLDI 1991 (the ZIV/SIV/MIV classification).
//   * M. Wolfe. High Performance Compilers for Parallel Computing, ch. 7.
//   * W. Pugh. The Omega Test. Supercomputing 1991.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_DEPENDENCE_ANALYSIS_DEPENDENCES_H
#define COMPALGO_DEPENDENCE_ANALYSIS_DEPENDENCES_H

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/PassManager.h"
#include <cstdint>
#include <optional>
#include <vector>

namespace llvm {
class Function;
class Instruction;
class raw_ostream;
} // namespace llvm

namespace compalgo {

class InductionVariables;
class PointsTo;
class NaturalLoops;
struct NaturalLoop;

/// One entry of a direction vector (section 2).
struct DirectionEntry {
  /// '<', '=', '>' or '*'.
  char Dir = '*';
  /// Set when the distance is a known number.
  std::optional<int64_t> Distance;
};

/// One dependence, from Src to Sink (section 5).
struct Dependence {
  enum KindTy { Flow, Anti, Output };

  llvm::Instruction *Src = nullptr;
  llvm::Instruction *Sink = nullptr;
  KindTy Kind = Flow;
  /// The common loops, outermost first.
  llvm::SmallVector<const NaturalLoop *, 4> Loops;
  /// One entry per common loop: lexicographically positive.
  llvm::SmallVector<DirectionEntry, 4> Vector;
  /// Aliasing was not known (section 6): the entries are only a split '*'.
  bool Confused = false;

  /// The level (1 = outermost) that carries it, or 0 if loop independent.
  unsigned carriedLevel() const;
};

/// Two accesses proved independent, and the test that did it.
struct Independence {
  llvm::Instruction *X = nullptr;
  llvm::Instruction *Y = nullptr;
  const char *Reason = nullptr;
};

/// The dependences between the loads and stores of a function's loops.
class Dependences {
public:
  /// \p PT, if given, tells different base pointers apart (section 6).
  Dependences(llvm::Function &F, const NaturalLoops &NL,
              const InductionVariables &IV, const PointsTo *PT = nullptr);

  /// Section 9: the dependences as if \p Second were the same loop as
  /// \p First (the caller checks that they run the same iterations).
  Dependences(llvm::Function &F, const NaturalLoops &NL,
              const InductionVariables &IV, const NaturalLoop &First,
              const NaturalLoop &Second);

  llvm::ArrayRef<Dependence> dependences() const { return Deps; }
  llvm::ArrayRef<Independence> independences() const { return Indeps; }

  void print(llvm::raw_ostream &OS) const;

private:
  friend class DependenceBuilder;
  std::vector<Dependence> Deps;
  std::vector<Independence> Indeps;
};

/// Computes the dependences from NaturalLoopsAnalysis and
/// InductionVariablesAnalysis. In builds with assertions enabled, checks
/// the distances against llvm::DependenceAnalysis (section 7).
class DependencesAnalysis
    : public llvm::AnalysisInfoMixin<DependencesAnalysis> {
  friend llvm::AnalysisInfoMixin<DependencesAnalysis>;
  static llvm::AnalysisKey Key;

public:
  using Result = Dependences;
  Result run(llvm::Function &F, llvm::FunctionAnalysisManager &FAM);
};

/// Prints every dependence and every proved independence:
/// `opt -passes='print<dependence>'`.
class DependencesPrinterPass
    : public llvm::OptionalPassInfoMixin<DependencesPrinterPass> {
  llvm::raw_ostream &OS;

public:
  explicit DependencesPrinterPass(llvm::raw_ostream &OS) : OS(OS) {}
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_DEPENDENCE_ANALYSIS_DEPENDENCES_H
