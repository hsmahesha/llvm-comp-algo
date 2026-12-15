//===- ValueRanges.h - Integer ranges by abstract interpretation -*- C++ -*-=//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// For every integer value, an interval [lo, hi] containing every value it
// can take at run time:
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes='print<value-ranges>' \
//         -disable-output test.ll
//
// The classic use is removing checks: in `for (i = 0; i < 100; ++i)`,
// i is in [0, 99] in the body, so `if (i < 100)` there is always true
// (FoldRangeChecks.h). It is SCCP (SCCP.h) with a richer lattice, and
// that lattice brings the one new problem worth knowing: widening.
//
// 1. THE LATTICE
// --------------
//
//                        [min, max]           everything: overdefined
//                       /          \
//                 [0, 5]   ...   [-3, 2]      intervals
//                    |              |
//                 [0, 0]   ...   [7, 7]       one value: SCCP's constants
//                       \          /
//                          empty              not reached yet: unknown
//
// The meet (here a join, going up) of [a, b] and [c, d] is [min(a, c),
// max(b, d)]: the smallest interval holding both. Signed values; an i1 is
// [0, 1]. Constants are [c, c], arguments, loads and calls [min, max].
//
// 2. TRANSFER FUNCTIONS
// ---------------------
// Each instruction maps operand intervals to a result interval: interval
// arithmetic.
//
//   add  [a, b] + [c, d]  = [a + c, b + d]
//   sub  [a, b] - [c, d]  = [a - d, b - c]
//   mul  the smallest and largest of the four corner products
//   and  with a non-negative operand [0, k]: [0, k]
//   srem by a constant c: |result| < |c|, with the sign of the dividend
//   icmp [0, 0] or [1, 1] when the intervals decide it, else [0, 1]
//   phi  the join of the incoming values on executable edges
//
// When a bound overflows the type, the result is [min, max]: the
// arithmetic wraps (nsw is ignored), and a wrapped value can be anything.
//
// 3. CONDITIONS REFINE RANGES
// ---------------------------
// Arithmetic alone knows little: in a loop `i < n` is what bounds i.
// Along the edge where `icmp slt %i, %x` is true, %i <= max(x) - 1. A use
// of %i in a block reached only through that edge (the block, and blocks
// below it with a single predecessor) sees the narrower interval:
//
//   header:  %i = phi [0, entry], [%i.next, latch]    [0, 100]
//            %c = icmp slt %i, 100
//            br %c, body, exit
//   body:    %i.next = add %i, 1     %i here is [0, 100] & [min, 99]
//                                    = [0, 99], so %i.next is [1, 100]
//
// The same goes for the false edge with the inverse predicate, for a
// phi's incoming value along its edge, and for the condition itself
// (below `br %c, A, B`, %c is true in A). LLVM's LazyValueInfo looks for
// conditions on dominating edges the same way. (An *e-SSA* form gives each
// refined use its own name, a pi-node, so a sparse solver could do this;
// this one is not sparse, section 5.)
//
// 4. WIDENING AND NARROWING
// -------------------------
// SCCP's lattice has height 3: a value changes at most twice, and the
// solver stops. Intervals are as high as the integers. In
//
//   for (i = 0; i < n; ++i)        n unknown
//
// i goes [0, 0], [0, 1], [0, 2], ...: 2^31 steps to the fixed point.
// *Widening* jumps: when a phi changes again, a bound that grew goes
// straight to min or max: [0, 2] then [0, max]. Each bound can jump once,
// so the solver ends quickly, at a sound but coarse answer.
//
// *Narrowing* then wins precision back. Evaluating every instruction again
// (no widening, keeping the intersection with the old interval) can only
// shrink intervals and stays sound. For i < 100 it gives the body's i as
// [0, max] & [min, 99] = [0, 99], %i.next as [1, 100], and the phi as
// [0, 100]: exact again. A few rounds suffice.
//
// This is *abstract interpretation* (Cousot and Cousot): a lattice,
// transfer functions, a fixed point, and widening for lattices of
// infinite height. Interviewers like asking "why does range analysis
// need widening when constant propagation does not?".
//
// 5. THE SOLVER
// -------------
// Round robin, in reverse postorder: evaluate every instruction of every
// executable block, until nothing changes; then the narrowing rounds.
// As in SCCP, a block is executable when an executable edge enters it,
// and a branch whose condition is [1, 1] or [0, 0] makes only one edge
// executable, so code behind decided branches does not pollute the
// joins. Round robin is simpler than SCCP's worklists, and re-evaluates
// more: with refined uses (section 3), a change of %x can change the
// range of a use of %i, which a worklist of %x's users would miss.
//
// 6. LIMITATIONS
// --------------
//   * Conditions are found only up chains of single-predecessor blocks:
//     a use below a join (a block with two predecessors) loses them.
//   * Conditions refine only the compared value itself, not values
//     derived from it (%i + 1 < n says nothing about %i here).
//   * Signed intervals only; unsigned compares are used when both sides
//     are non-negative.
//   * Integers of at most 64 bits.
//
// References:
//   * P. Cousot, R. Cousot. Abstract Interpretation: A Unified Lattice
//     Model for Static Analysis of Programs. POPL 1977.
//   * R. Bodik, R. Gupta, V. Sarkar. ABCD: Eliminating Array Bounds Checks
//     on Demand. PLDI 2000.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_SPARSE_ANALYSIS_VALUERANGES_H
#define COMPALGO_SPARSE_ANALYSIS_VALUERANGES_H

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/IR/InstrTypes.h"
#include "llvm/IR/PassManager.h"
#include <cstdint>
#include <optional>

namespace llvm {
class BasicBlock;
class Function;
class Instruction;
class Type;
class Value;
class raw_ostream;
} // namespace llvm

namespace compalgo {

/// Section 1: an interval of signed values, or empty.
struct Range {
  bool Empty = true;
  int64_t Lo = 0, Hi = 0;

  static Range of(int64_t Lo, int64_t Hi) { return {false, Lo, Hi}; }
  /// [min, max] of \p Ty: [0, 1] for i1.
  static Range full(llvm::Type *Ty);
  bool isSingle() const { return !Empty && Lo == Hi; }
  Range join(const Range &O) const;
  Range intersect(const Range &O) const;
  bool operator==(const Range &O) const {
    return Empty == O.Empty && (Empty || (Lo == O.Lo && Hi == O.Hi));
  }
  bool operator!=(const Range &O) const { return !(*this == O); }
};

/// Section 2: the integer compare \p Pred of values in \p A and \p B:
/// true, false, or either (nullopt).
std::optional<bool> decideCompare(llvm::CmpInst::Predicate Pred, Range A,
                                  Range B);

class ValueRanges {
public:
  explicit ValueRanges(llvm::Function &F);

  /// The range of \p V (an integer of at most 64 bits) anywhere.
  Range get(const llvm::Value *V) const;
  /// Section 3: the range of operand \p V as used by \p User.
  Range getAt(llvm::Value *V, const llvm::Instruction *User) const;
  /// Section 3: the range of \p V along the edge \p From -> \p To.
  Range getOnEdge(llvm::Value *V, const llvm::BasicBlock *From,
                  const llvm::BasicBlock *To) const {
    return refine(V, get(V), From, To);
  }
  bool isExecutable(const llvm::BasicBlock *From,
                    const llvm::BasicBlock *To) const {
    return ExecutableEdges.contains({From, To});
  }
  bool isExecutable(const llvm::BasicBlock *BB) const {
    return Executable.contains(BB);
  }

  void print(llvm::raw_ostream &OS) const;

private:
  Range evaluate(const llvm::Instruction &I) const;
  Range refine(llvm::Value *V, Range R, const llvm::BasicBlock *From,
               const llvm::BasicBlock *To) const;
  /// One round over the function; true if anything changed.
  bool round(bool Narrowing);

  llvm::Function &F;
  llvm::DenseMap<const llvm::Value *, Range> State;
  llvm::DenseMap<const llvm::Value *, unsigned> Changes; // For widening.
  llvm::DenseSet<const llvm::BasicBlock *> Executable;
  llvm::DenseSet<std::pair<const llvm::BasicBlock *, const llvm::BasicBlock *>>
      ExecutableEdges;
};

class ValueRangesAnalysis
    : public llvm::AnalysisInfoMixin<ValueRangesAnalysis> {
  friend llvm::AnalysisInfoMixin<ValueRangesAnalysis>;
  static llvm::AnalysisKey Key;

public:
  using Result = ValueRanges;
  ValueRanges run(llvm::Function &F, llvm::FunctionAnalysisManager &FAM);
};

/// `opt -passes='print<value-ranges>'`.
class ValueRangesPrinterPass
    : public llvm::OptionalPassInfoMixin<ValueRangesPrinterPass> {
  llvm::raw_ostream &OS;

public:
  explicit ValueRangesPrinterPass(llvm::raw_ostream &OS) : OS(OS) {}
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_SPARSE_ANALYSIS_VALUERANGES_H
