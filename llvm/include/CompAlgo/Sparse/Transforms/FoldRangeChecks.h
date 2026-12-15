//===- FoldRangeChecks.h - Compares decided by value ranges -----*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Replace every integer compare whose result the value ranges decide
// (ValueRanges.h) by true or false:
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes=fold-range-checks -S test.ll
//
// 1. BOUNDS-CHECK ELIMINATION
// ---------------------------
// Safe languages (Java, Rust, Swift) check every array index:
//
//   for (i = 0; i < 100; ++i)
//     if (i >= 0 && i < 100) a[i] = ...; else throw;
//
// In the body, i is in [0, 99]: both checks are true. Each compare becomes
// a constant, the branches on them become unconditional for SCCP or CFG
// simplification to fold, and the throwing path disappears. A compare is
// replaced where it is computed, so its range already includes the
// conditions of the branches above it (ValueRanges.h, section 3).
//
// 2. WHY NOT SCCP?
// ----------------
// SCCP knows only constants: i is overdefined in the loop, so `i < 100`
// is too. Ranges are what decide it. LLVM folds compares like this in
// CorrelatedValuePropagation, from LazyValueInfo's ranges, and in IPSCCP,
// whose lattice holds ranges as well as constants.
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_SPARSE_TRANSFORMS_FOLDRANGECHECKS_H
#define COMPALGO_SPARSE_TRANSFORMS_FOLDRANGECHECKS_H

#include "llvm/IR/PassManager.h"

namespace compalgo {

class FoldRangeChecksPass
    : public llvm::OptionalPassInfoMixin<FoldRangeChecksPass> {
public:
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_SPARSE_TRANSFORMS_FOLDRANGECHECKS_H
