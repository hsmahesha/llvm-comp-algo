//===- ControlDependence.h - Control dependence ----------------*- C++ -*-===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Control dependence: which branches decide whether a block runs. The
// first lesson of layer 3, and the prerequisite of aggressive dead code
// elimination (ADCE, next), which keeps a branch only if something useful
// is control dependent on it.
//
// Like post-dominators (layer 1), this lesson adds no new algorithm: it is
// layer 0's dominance frontier (DominanceFrontierCytron.h) run on layer 1's
// post-dominator tree (PostDominators.h). Both were written as templates
// over llvm::GraphTraits, and this is where that pays off.
//
// 1. WHAT IS CONTROL DEPENDENCE?
// ------------------------------
// Block Y is *control dependent* on block X if X ends in a branch that
// decides whether Y runs: one way out of X guarantees that Y runs, another
// way may skip Y. Formally (Ferrante, Ottenstein and Warren):
//
//   Y is control dependent on X iff X has a successor S such that
//     (a) Y post-dominates S        (taking the edge X -> S forces Y), and
//     (b) Y does not strictly post-dominate X
//                                   (X itself does not force Y).
//
// Examples:
//   * if/else: the then and else blocks are control dependent on the
//     branch; the join, which runs either way, is not.
//   * while loop: the body is control dependent on the header's branch,
//     and so is the header itself: whether it runs AGAIN is decided by its
//     own branch.
//   * Early return: everything after `if (c) return;` is control dependent
//     on that branch.
//   * Nested ifs: the inner block is control dependent on the inner branch
//     only. Control dependence is not transitive: the outer branch decides
//     whether the inner branch runs, and the inner branch decides the rest.
//
// A block that depends on nothing runs whenever the function runs (it
// post-dominates the entry block).
//
// 2. NOT A DATAFLOW PROBLEM
// -------------------------
// Unlike layer 2, there are no facts flowing along edges and no fixed
// point: control dependence is a property of the shape of the CFG, read
// off the post-dominator tree. It is computed once, in time proportional
// to its size.
//
// 3. METHOD 1: THE REVERSE DOMINANCE FRONTIER
// -------------------------------------------
// Recall (DominanceFrontierCytron.h): Z is in DF(Y) if Y dominates a
// predecessor of Z, but does not strictly dominate Z. That is where Y's
// dominance stops.
//
// Run the same definition on the reverse CFG, where "dominates" means
// "post-dominates" and "predecessor" means CFG successor:
//
//   X is in RDF(Y) iff Y post-dominates a CFG successor S of X,
//                      but does not strictly post-dominate X.
//
// That is exactly conditions (a) and (b) of section 1. So
//
//   Y is control dependent on X  <=>  X is in the reverse dominance
//                                     frontier of Y.
//
// In the reverse CFG, a branch block is a *join point*, and that is what
// dominance frontiers find. The code is two lines: take the post-dominator
// tree, run CytronDominanceFrontier on it.
//
// 4. METHOD 2: WALKING UP FROM EACH EDGE
// --------------------------------------
// The original algorithm of Ferrante et al. looks at each CFG edge
// X -> S where S does not STRICTLY post-dominate X (so X really branches),
// and walks up the post-dominator tree:
//
//   Y = S
//   while Y != ipdom(X):
//     mark Y control dependent on X
//     Y = ipdom(Y)
//
// The blocks on the way post-dominate S but do not strictly post-dominate
// X: exactly section 1.
//
// Mind the word "strictly". A self-loop X -> X has S = X, and X
// post-dominates itself, but not strictly: the walk starts at X and marks
// X control dependent on itself, as section 1 says it should (its branch
// decides whether it runs again). Skipping every S that post-dominates X
// would miss it.
//
// This method also tells WHICH edge of X controls Y, i.e. on which outcome
// of the branch Y runs. Uses like if-conversion need that label; ADCE does
// not. ControlDependence.cpp runs this method as the self-check.
//
// 5. WORKED EXAMPLE
// -----------------
//   entry:  br i1 %c, label %then, label %else
//   then:   br i1 %d, label %inner, label %join
//   inner:  br label %join
//   else:   br label %join
//   join:   ret void
//
// %join post-dominates every block, so ipdom is %join for all others.
//
//   edge             S strictly pdom X?    walk from S up to ipdom(X)
//   entry -> then    no                    then          (stop at join)
//   entry -> else    no                    else          (stop at join)
//   then  -> inner   no                    inner         (stop at join)
//   then  -> join    yes                   -
//   inner -> join, else -> join: X has one successor, which post-dominates
//   it.
//
//   block   control dependent on
//   entry   none
//   then    entry
//   inner   then        (not entry: not transitive)
//   else    entry
//   join    none        (runs whichever way the branches go)
//
// 6. WHO USES IT
// --------------
//   * ADCE (next in this layer): if a live instruction is in Y, every
//     branch Y is control dependent on is live too. A branch that nothing
//     live depends on is dead, and is turned into a jump to its ipdom.
//   * If-conversion: replace a branch by predicated code, each instruction
//     guarded by the condition it is control dependent on.
//   * The program dependence graph (PDG): data plus control dependences,
//     used for slicing, parallelization and loop distribution.
//   * GPU divergence analysis: a value is divergent if it is control
//     dependent on a branch that threads take different ways
//     (LLVM's UniformityAnalysis, with a refined "sync dependence").
//
// LLVM has no standalone control dependence analysis. Its ADCE computes the
// same thing as an iterated reverse dominance frontier
// (ReverseIDFCalculator).
//
// 7. LIMITATIONS
// --------------
//   * A block with no path to an exit (an infinite loop) has no
//     post-dominators (PostDominators.h), so it gets no answer here.
//   * Worse, paths that never exit are ignored. In
//         entry: br i1 %c, label %spin, label %exit
//     %exit post-dominates %entry (every path that EXITS goes through it),
//     so %exit is not control dependent on %entry, although the branch
//     decides whether %exit runs. ADCE must therefore keep branches into
//     code that never exits. (LLVM's post-dominator tree connects such
//     code to the virtual exit instead; that changes which blocks count as
//     control dependent, but the problem does not go away.)
//
// References:
//   * J. Ferrante, K. Ottenstein, J. Warren. The Program Dependence Graph
//     and Its Use in Optimization. TOPLAS 9(3), 1987.
//   * R. Cytron, J. Ferrante, B. Rosen, M. Wegman, F. Zadeck. Efficiently
//     Computing Static Single Assignment Form and the Control Dependence
//     Graph. TOPLAS 13(4), 1991. (Section 6: control dependence as the
//     reverse dominance frontier.)
//   * K. Cooper, L. Torczon. Engineering a Compiler, 2nd ed., chapter
//     10.2.1 (control dependence in dead code elimination).
//
//===----------------------------------------------------------------------===//

#ifndef COMPALGO_SPARSE_ANALYSIS_CONTROLDEPENDENCE_H
#define COMPALGO_SPARSE_ANALYSIS_CONTROLDEPENDENCE_H

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/IR/PassManager.h"

namespace llvm {
class BasicBlock;
class Function;
class raw_ostream;
} // namespace llvm

namespace compalgo {

class PostDomTree;

/// The control dependences of a function's blocks.
class ControlDependence {
public:
  ControlDependence(llvm::Function &F, const PostDomTree &PDT);

  /// The blocks \p BB is control dependent on, in function order. Empty if
  /// BB runs whenever the function runs, or if it never reaches an exit.
  llvm::ArrayRef<llvm::BasicBlock *>
  controllers(const llvm::BasicBlock *BB) const;

  /// False if no path leads from \p BB to an exit: then BB has no answer
  /// (section 7).
  bool reachesExit(const llvm::BasicBlock *BB) const {
    return !NoExit.contains(BB);
  }

private:
  llvm::DenseMap<const llvm::BasicBlock *,
                 llvm::SmallVector<llvm::BasicBlock *, 2>>
      Controllers;
  llvm::DenseSet<const llvm::BasicBlock *> NoExit;
};

/// Analysis pass: control dependence from PostDominatorsAnalysis. In builds
/// with assertions enabled, checks it against the edge walk (section 4).
class ControlDependenceAnalysis
    : public llvm::AnalysisInfoMixin<ControlDependenceAnalysis> {
  friend llvm::AnalysisInfoMixin<ControlDependenceAnalysis>;
  static llvm::AnalysisKey Key;

public:
  using Result = ControlDependence;
  Result run(llvm::Function &F, llvm::FunctionAnalysisManager &FAM);
};

/// Prints what each block is control dependent on:
/// `opt -passes='print<control-dependence>'`.
class ControlDependencePrinterPass
    : public llvm::OptionalPassInfoMixin<ControlDependencePrinterPass> {
  llvm::raw_ostream &OS;

public:
  explicit ControlDependencePrinterPass(llvm::raw_ostream &OS) : OS(OS) {}
  llvm::PreservedAnalyses run(llvm::Function &F,
                              llvm::FunctionAnalysisManager &FAM);
};

} // namespace compalgo

#endif // COMPALGO_SPARSE_ANALYSIS_CONTROLDEPENDENCE_H
