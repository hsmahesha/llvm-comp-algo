//===- SLPVectorizer.h - Superword-level parallelism -------------*- C++
//-*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// SLP (superword-level parallelism) vectorization: find four isomorphic
// statements in straight-line code and do them with one vector
// instruction each. No loop is needed. LLVM's version is slp-vectorizer
// (SLPVectorizer.cpp).
//
// 1. THE IDEA
// -----------
//   A[0] = B[0] + C[0];
//   A[1] = B[1] + C[1];       =>   A[0:4] = B[0:4] + C[0:4]
//   A[2] = B[2] + C[2];
//   A[3] = B[3] + C[3];
//
// Such code comes from hand-unrolled loops, from full unrolling (layer 7),
// and from structs and small arrays (x, y, z, w). The loop vectorizer
// (LoopVectorizer.h) works across iterations; SLP works across statements
// of one block. LLVM runs both.
//
// 2. SEEDS: CONSECUTIVE STORES
// ----------------------------
// The search starts from stores, because a vector store needs its 4 lanes
// at consecutive addresses, and that is easy to check: the same base and
// array type, the same indices but the last, and last indices X + 0, X + 1,
// X + 2, X + 3 for one value X (or constants). Four such stores, ordered by
// address, are a *seed*, lane 0 to lane 3.
//
// 3. THE TREE: BOTTOM-UP FROM THE STORES
// --------------------------------------
// The stored values form a *bundle* of 4 values, one per lane. A bundle is
//
//   * a vector instruction, if its 4 values are instructions of the same
//     kind (same opcode, types, and compare predicate) in the block, each
//     used only once: then their operands, lane by lane, form the bundles
//     below it;
//   * a vector load, if they are 4 loads from consecutive addresses (the
//     test of section 2);
//   * a constant vector, if they are constants;
//   * a splat, if they are the same value 4 times;
//   * otherwise a *gather*: the 4 scalars put into a vector one by one
//     with insertelement.
//
// This is LLVM's buildTree in miniature. LLVM also tries swapping the
// operands of commutative instructions to make lanes match (b + c vs
// c + b), handles values used outside the tree (extractelement), and other
// widths; not here.
//
// 4. COST
// -------
// Every vector node (store, load, instruction) replaces 4 scalar
// instructions by 1: it saves 3. A gather costs 4 insertelements, a splat
// 1, a constant vector nothing. The tree is vectorized if the total saving
// is positive. With mismatched operations (b + c next to b - c) the tree
// is just a gather under a store: 3 - 4 < 0, not worth it. LLVM's cost
// model asks the target (TargetTransformInfo) for each instruction's real
// cost.
//
// 5. MEMORY ORDER
// ---------------
// The vector code goes where the last store of the seed was: the scalar
// loads and the other stores move down to it. That is legal only if
// nothing in between could change what they read or write:
//
//   * no other store or call between the first instruction of the tree
//     and the last store;
//   * no load after a seed store that may read what it wrote (same base,
//     or bases that are not two different identified objects: allocas,
//     globals, noalias arguments). A[1] = A[0] + 1; A[2] = A[1] + 1; ...
//     reads A[1] after it is written: a vector load at the end would read
//     the old value, and the moved store would come too late for a load
//     outside the tree.
//
// LLVM schedules the bundles instead, with the dependences between the
// block's memory accesses, and only refuses what truly conflicts.
//
// 6. LIMITATIONS
// --------------
//   * Exactly 4 lanes; seeds are stores only (LLVM also starts from
//     reductions, compares and phis).
//   * Integers and floats; one tree per seed, values used only inside it.
//
// References:
//   * S. Larsen, S. Amarasinghe. Exploiting Superword Level Parallelism
//     with Multimedia Instruction Sets. PLDI 2000.
//   * I. Rosen, D. Nuzman, A. Zaks. Loop-Aware SLP in GCC. GCC Developers'
//     Summit 2007 (the bottom-up tree from stores).
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_VECTORIZATION_TRANSFORMS_SLPVECTORIZER_H
#define COMPALGO_VECTORIZATION_TRANSFORMS_SLPVECTORIZER_H

#include "llvm/IR/PassManager.h"

namespace compalgo {

/// Vectorizes groups of 4 consecutive stores and the isomorphic trees
/// that compute their values: `opt -passes=vectorize-slp`.
class SLPVectorizerPass
    : public llvm::OptionalPassInfoMixin<SLPVectorizerPass> {
public:
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_VECTORIZATION_TRANSFORMS_SLPVECTORIZER_H
