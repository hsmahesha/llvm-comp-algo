//===- InductionVariables.h - Induction variables, a mini-SCEV --*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Induction variables, described the way LLVM's ScalarEvolution (SCEV)
// describes them, for the simplest cases: a mini-SCEV. Strength reduction
// (StrengthReduction.h) is built on it, as LLVM's loop-reduce is built on
// SCEV.
//
// 1. RECURRENCES
// --------------
// An *induction variable* (IV) changes by the same amount on every
// iteration of a loop. SCEV writes it as an *add recurrence*:
//
//   {Start, +, Step}<%loop>   the value Start + k * Step on iteration k
//                             (k = 0, 1, 2, ...)
//
//   for (i = 0; i < n; i++)    %i   = {0, +, 1}<%loop>
//     t = 4 * i + 8;           %t   = {8, +, 4}<%loop>
//
// Start and Step are *loop invariant*. Here they are linear expressions:
// a constant plus invariant values times constants, like `4*%a + 8`. A
// product of two invariants (%a * %n) is one opaque invariant value.
//
// 2. BASIC IVS ARE CYCLES: SCCS
// -----------------------------
// Draw the SSA graph of the loop: an edge from each instruction to each of
// its operands inside the loop. A value that depends on itself through the
// back edge lies on a cycle, through a phi of the header:
//
//   %i      = phi [0, %preheader], [%i.next, %latch]      %i -> %i.next
//   %i.next = add %i, %s                                  %i.next -> %i
//
// So a basic IV is a strongly connected component (layer 0's SCC.h) of
// that graph, containing one header phi, whose other members each add or
// subtract a loop invariant to one other member. Then
//
//   Start = the phi's value from the preheader
//   Step  = the sum of the invariants added around the cycle
//
// (Each member has exactly one operand in the SCC, so the SCC is a single
// cycle, and every member runs once per iteration.) Wolfe's "Beyond
// Induction Variables" (PLDI 1992) introduced the SCC view; SCEV's
// analysis of phis does the same with a walk around the cycle.
//
// 3. DERIVED IVS: THE ALGEBRA
// ---------------------------
// Other values are built from IVs. Treating an invariant I as {I, +, 0}:
//
//   {S1, +, T1} + {S2, +, T2}  =  {S1 + S2, +, T1 + T2}     (also with -)
//   c * {S, +, T}              =  {c*S, +, c*T}             (c a constant)
//   {S, +, T} << c             =  {S * 2^c, +, T * 2^c}
//
// Everything else is "not known" here. Full SCEV goes further:
//   * i * i, and accumulators like `s += i`, are *nested* recurrences,
//     {0, +, {1, +, 1}}, whose step is itself a recurrence;
//   * sext/zext/trunc, smin/smax, udiv;
//   * *wrap flags*: whether {0, +, 1} on i8 may wrap past 127 decides
//     whether `sext {0,+,1}` is {0,+,1} on i32. Section 4 shows why that
//     matters.
// Here, arithmetic is done in 64 bits, as if nothing wraps.
//
// 4. TRIP COUNT
// -------------
// SCEV's *backedge-taken count* is how many times the back edge is taken:
// the trip count minus 1, when the loop runs at all. For a loop with one
// exiting block (the header or the latch) that branches on
// `icmp R, N`, R = {S, +, T} a recurrence and N invariant, the exit is
// taken on the first iteration k whose test says "leave":
//
//   leave when R == N, T = +1:          k = N - S
//   leave when R == N, T = -1:          k = S - N
//   leave when R >= N, T = +1:          k = N - S   (if S <= N, else 0)
//   leave when R <= N, T = -1:          k = S - N   (if S >= N, else 0)
//
// ("leave when R >= N" is how `while (i < n)` looks: the branch leaves on
// the opposite of its loop condition.) With constants, the "if" is decided
// and the count is a number. Anything else is "unknown"; two cases worth
// knowing:
//
//   * Step 2 with `!=`: `for (i = 0; i != n; i += 2)` never ends if n is
//     odd, until i wraps around; the count depends on wrapping.
//   * Overflow: `for (i = 0; i <= n; i++)` runs n + 1 times, which
//     overflows when n is the largest value: the loop is infinite. This is
//     why SCEV tracks wrap flags, and why `i < n` loops are easier.
//
// 5. WHAT IS CHECKED
// ------------------
// In builds with assertions enabled, every recurrence found here is
// compared with LLVM's ScalarEvolution: the recurrence is built as a SCEV
// with getAddRecExpr and must be the very same node as SE.getSCEV() of the
// value (SCEV nodes are unique, so equal means identical). Backedge-taken
// counts are compared too, when both sides know them.
//
// 6. LIMITATIONS
// --------------
//   * A loop needs a preheader and a single latch to have basic IVs.
//   * A value belongs to its innermost loop: an inner-loop instruction
//     using the outer loop's IV is invariant in the inner loop, and is
//     not shown as a recurrence of the outer one.
//   * Integers up to 64 bits.
//
// References:
//   * M. Wolfe. Beyond Induction Variables. PLDI 1992.
//   * O. Bachmann, P. Wang, E. Zima. Chains of Recurrences: A Method to
//     Expedite the Evaluation of Closed-Form Functions. ISSAC 1994.
//   * K. Cooper, L. Torczon. Engineering a Compiler, 2nd ed., chapter
//     10.7.2 (induction variables as SCCs).
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_LOOPS_ANALYSIS_INDUCTIONVARIABLES_H
#define COMPALGO_LOOPS_ANALYSIS_INDUCTIONVARIABLES_H

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/PassManager.h"
#include <cstdint>
#include <string>

namespace llvm {
class Function;
class ICmpInst;
class Instruction;
class Type;
class Value;
class raw_ostream;
} // namespace llvm

namespace compalgo {

class NaturalLoops;
struct NaturalLoop;

/// A loop-invariant linear expression: Const + sum of Coeff * Value
/// (section 1).
struct LinearExpr {
  int64_t Const = 0;
  /// Invariant values and their coefficients, in the order first added.
  llvm::MapVector<llvm::Value *, int64_t> Terms;

  static LinearExpr constant(int64_t C) {
    LinearExpr E;
    E.Const = C;
    return E;
  }
  bool isConstant() const { return Terms.empty(); }
  bool isZero() const { return isConstant() && Const == 0; }

  LinearExpr operator+(const LinearExpr &O) const;
  LinearExpr operator-(const LinearExpr &O) const;
  LinearExpr scaled(int64_t C) const;

  /// Prints e.g. "4*%a + 8", "%n - 1", "0".
  void print(llvm::raw_ostream &OS) const;
};

/// {Start, +, Step}<Loop> (section 1). Step is never zero.
struct Recurrence {
  const NaturalLoop *Loop = nullptr;
  LinearExpr Start;
  LinearExpr Step;
  bool IsBasic = false; // A header phi (section 2), not derived (section 3).
};

/// The recurrences and backedge-taken counts of a function's loops.
class InductionVariables {
public:
  InductionVariables(llvm::Function &F, const NaturalLoops &NL);

  /// The recurrence \p V is, in its innermost loop, or null.
  const Recurrence *getRecurrence(const llvm::Value *V) const;

  /// The values that are recurrences of \p L, in reverse postorder.
  llvm::ArrayRef<llvm::Instruction *> recurrencesOf(const NaturalLoop &L) const;

  void print(llvm::raw_ostream &OS, const NaturalLoops &NL) const;

  /// Section 4: a backedge-taken count. If Condition is not empty, the
  /// count holds only under it (e.g. "0 <= %n"; otherwise it is 0).
  struct TripCount {
    LinearExpr Count;
    std::string Condition;
    llvm::Type *Ty = nullptr;      // The type of the compared values.
    llvm::ICmpInst *Cmp = nullptr; // The exit test,
    bool ExitOnTrue = false;       // and the branch leaves when it is true.
  };
  const TripCount *getTripCount(const NaturalLoop &L) const;

private:
  friend class InductionVariablesBuilder;
  llvm::DenseMap<const llvm::Value *, Recurrence> Recs;
  llvm::DenseMap<const NaturalLoop *, llvm::SmallVector<llvm::Instruction *, 4>>
      ByLoop;
  llvm::DenseMap<const NaturalLoop *, TripCount> Counts;
};

/// Computes the recurrences from NaturalLoopsAnalysis. In builds with
/// assertions enabled, checks them against llvm::ScalarEvolution.
class InductionVariablesAnalysis
    : public llvm::AnalysisInfoMixin<InductionVariablesAnalysis> {
  friend llvm::AnalysisInfoMixin<InductionVariablesAnalysis>;
  static llvm::AnalysisKey Key;

public:
  using Result = InductionVariables;
  Result run(llvm::Function &F, llvm::FunctionAnalysisManager &FAM);
};

/// Prints every loop's recurrences and backedge-taken count:
/// `opt -passes='print<induction-vars>'`.
class InductionVariablesPrinterPass
    : public llvm::OptionalPassInfoMixin<InductionVariablesPrinterPass> {
  llvm::raw_ostream &OS;

public:
  explicit InductionVariablesPrinterPass(llvm::raw_ostream &OS) : OS(OS) {}
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_LOOPS_ANALYSIS_INDUCTIONVARIABLES_H
