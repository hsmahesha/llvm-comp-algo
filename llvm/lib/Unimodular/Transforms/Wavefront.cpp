//===- Wavefront.cpp - Parallel inner loops by skewing --------------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The explanation is in include/CompAlgo/Unimodular/Transforms/Wavefront.h;
// the section numbers below refer to it.
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Unimodular/Transforms/Wavefront.h"
#include "CompAlgo/Essentials/Analysis/NaturalLoops.h"
#include "CompAlgo/Loops/Analysis/InductionVariables.h"
#include "CompAlgo/Unimodular/Analysis/IterationSpace.h"
#include "CompAlgo/Unimodular/Transforms/UnimodularTransform.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Metadata.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Support/Debug.h"
#include "llvm/Support/raw_ostream.h"

using namespace llvm;

#define DEBUG_TYPE "wavefront"

namespace compalgo {

namespace {

/// The smallest value entry \p E can take, or nullopt if unbounded.
std::optional<int64_t> smallest(const DirectionEntry &E) {
  if (E.Distance)
    return *E.Distance;
  if (E.Dir == '<')
    return 1;
  if (E.Dir == '=')
    return 0;
  return std::nullopt; // '>' or '*'.
}

/// Section 4: can the innermost loop carry \p D? Only if all the outer
/// entries can be 0.
bool innermostMayCarry(ArrayRef<DirectionEntry> D) {
  for (unsigned K = 0; K + 1 < D.size(); ++K) {
    bool CanBeZero = D[K].Distance ? *D[K].Distance == 0 : D[K].Dir != '<';
    if (!CanBeZero)
      return false;
  }
  return true;
}

/// Section 2: pi . d >= 1 for pi = (1, ..., 1).
bool timeVectorWorks(ArrayRef<DirectionEntry> D) {
  int64_t Sum = 0;
  for (const DirectionEntry &E : D) {
    std::optional<int64_t> S = smallest(E);
    if (!S)
      return false;
    Sum += *S;
  }
  return Sum >= 1;
}

/// Section 3: pi = (1, ..., 1) on top, then e_0 .. e_(n-2).
IntMatrix wavefrontMatrix(unsigned Depth) {
  IntMatrix T(Depth);
  for (unsigned C = 0; C < Depth; ++C)
    T.at(0, C) = 1;
  for (unsigned R = 1; R < Depth; ++R)
    T.at(R, R - 1) = 1;
  return T;
}

/// Marks the loop of \p Latch parallel: !llvm.loop !{self,
/// !{"llvm.loop.parallel"}} on its back edge.
void markParallel(BasicBlock *Latch) {
  LLVMContext &Ctx = Latch->getContext();
  MDNode *Prop = MDNode::get(Ctx, MDString::get(Ctx, "llvm.loop.parallel"));
  MDNode *Id = MDNode::getDistinct(Ctx, {nullptr, Prop});
  Id->replaceOperandWith(0, Id);
  Latch->getTerminator()->setMetadata(LLVMContext::MD_loop, Id);
}

} // namespace

PreservedAnalyses WavefrontPass::run(Function &F,
                                     FunctionAnalysisManager &FAM) {
  const IterationSpaces &IS = FAM.getResult<IterationSpaceAnalysis>(F);
  const InductionVariables &IV = FAM.getResult<InductionVariablesAnalysis>(F);

  bool Changed = false;
  for (const LoopNest &N : IS.nests()) {
    unsigned Depth = N.Loops.size();
    if (Depth < 2)
      continue;
    LLVM_DEBUG(dbgs() << "wavefront: nest %"
                      << N.Loops.front()->Header->getName() << ": ");
    // Section 4.
    if (llvm::none_of(N.DependenceVectors,
                      [](auto &D) { return innermostMayCarry(D); })) {
      LLVM_DEBUG(dbgs() << "the innermost loop is already parallel\n");
      continue;
    }
    if (!llvm::all_of(N.DependenceVectors,
                      [](auto &D) { return timeVectorWorks(D); })) {
      LLVM_DEBUG(dbgs() << "the time vector (1, ..., 1) does not work\n");
      continue;
    }
    IntMatrix T = wavefrontMatrix(Depth);
    assert(T.isUnimodular() && isLegalTransform(N, T) &&
           "pi . d >= 1 makes the wavefront legal");
    std::string Why;
    SmallVector<BasicBlock *, 4> Latches;
    if (!transformNest(N, T, IV, Why, &Latches)) {
      LLVM_DEBUG(dbgs() << "not transformed: " << Why << '\n');
      continue;
    }
    LLVM_DEBUG(dbgs() << "skewed, the inner loops are parallel\n");
    for (unsigned K = 1; K < Depth; ++K)
      markParallel(Latches[K]);
    Changed = true;
  }
  if (!Changed)
    return PreservedAnalyses::all();
  assert(!verifyFunction(F, &errs()) && "wavefront broke the IR");
  return PreservedAnalyses::none();
}

} // namespace compalgo
