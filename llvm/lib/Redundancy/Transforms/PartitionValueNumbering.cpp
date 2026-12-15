//===- PartitionValueNumbering.cpp - Optimistic GVN by partitioning -------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Optimistic value numbering by partition refinement. The explanation, with
// a worked example, is in
// include/CompAlgo/Redundancy/Transforms/PartitionValueNumbering.h; the
// section numbers below refer to it.
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes=partition-value-numbering \
//         -S test.ll
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Redundancy/Transforms/PartitionValueNumbering.h"
#include "CompAlgo/Foundations/Analysis/DomTree.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include <map>
#include <tuple>
#include <utility>
#include <vector>

#ifndef NDEBUG
#include "llvm/IR/Verifier.h"
#include "llvm/Support/raw_ostream.h"
#endif

using namespace llvm;

namespace compalgo {

namespace {

/// Section 2a: the instructions that take part. Everything else (memory,
/// side effects, allocas, ...) is a class of its own.
bool participates(const Instruction &I) {
  return isa<BinaryOperator, CmpInst, CastInst, PHINode, SelectInst,
             GetElementPtrInst>(I);
}

class Partition {
public:
  /// \p Members: the participating instructions, in reverse postorder.
  explicit Partition(ArrayRef<Instruction *> Members) : Members(Members) {
    initialClasses();
    while (refine())
      ;
  }

  unsigned classOf(Value *V) {
    auto [It, Inserted] = ClassOf.insert({V, NumClasses});
    if (Inserted)
      ++NumClasses;
    return It->second;
  }

  /// Section 2b: the classes of \p I's operands, position by position. A
  /// phi's are in the order of its block's predecessors, the same for every
  /// phi of the block.
  std::vector<unsigned> operandClasses(Instruction *I) {
    std::vector<unsigned> Ops;
    if (auto *Phi = dyn_cast<PHINode>(I)) {
      for (BasicBlock *Pred : predecessors(Phi->getParent()))
        Ops.push_back(classOf(Phi->getIncomingValueForBlock(Pred)));
      return Ops;
    }
    for (Value *Op : I->operands())
      Ops.push_back(classOf(Op));
    if (I->isCommutative() && Ops[0] > Ops[1])
      std::swap(Ops[0], Ops[1]);
    return Ops;
  }

private:
  /// Section 2a: one class per kind of operation.
  void initialClasses() {
    using Kind =
        std::tuple<unsigned, unsigned, Type *, Type *, BasicBlock *, unsigned>;
    std::map<Kind, unsigned> ByKind;
    for (Instruction *I : Members) {
      auto *Cmp = dyn_cast<CmpInst>(I);
      auto *GEP = dyn_cast<GetElementPtrInst>(I);
      Kind K{I->getOpcode(),
             Cmp ? unsigned(Cmp->getPredicate()) : 0u,
             I->getType(),
             GEP ? GEP->getSourceElementType() : nullptr,
             isa<PHINode>(I) ? I->getParent() : nullptr, // Section 2a.
             I->getNumOperands()};
      auto [It, Inserted] = ByKind.insert({K, NumClasses});
      if (Inserted)
        ++NumClasses;
      ClassOf[I] = It->second;
    }
  }

  /// Section 2b: one round of splitting. Every member's new class is
  /// (old class, operand classes); all are computed from the old classes,
  /// then applied together. Returns true if some class split.
  bool refine() {
    std::map<std::pair<unsigned, std::vector<unsigned>>, unsigned> Split;
    DenseSet<unsigned> OldClasses;
    std::vector<unsigned> NewClass;
    for (Instruction *I : Members) {
      OldClasses.insert(ClassOf[I]);
      auto [It, Inserted] =
          Split.insert({{ClassOf[I], operandClasses(I)}, NumClasses});
      if (Inserted)
        ++NumClasses; // Fresh numbers: never confused with old ones.
      NewClass.push_back(It->second);
    }
    for (unsigned K = 0; K != Members.size(); ++K)
      ClassOf[Members[K]] = NewClass[K];
    return Split.size() != OldClasses.size();
  }

  ArrayRef<Instruction *> Members;
  DenseMap<Value *, unsigned> ClassOf;
  unsigned NumClasses = 0;
};

#ifndef NDEBUG
/// Self-check: the partition is consistent (section 2): in each class,
/// every member has the same operation and the same operand classes as the
/// first member seen.
void checkConsistent(Partition &P, ArrayRef<Instruction *> Members) {
  DenseMap<unsigned, Instruction *> First;
  for (Instruction *I : Members) {
    auto [It, Inserted] = First.insert({P.classOf(I), I});
    Instruction *F = It->second;
    if (Inserted)
      continue;
    bool Same = F->getOpcode() == I->getOpcode() &&
                F->getType() == I->getType() &&
                (!isa<PHINode>(I) || F->getParent() == I->getParent()) &&
                P.operandClasses(F) == P.operandClasses(I);
    if (!Same) {
      errs() << "partition: " << *F << "\n  and " << *I
             << "\n  share a class but differ\n";
      llvm_unreachable("the partition is not consistent");
    }
  }
}
#endif

/// True if \p A dominates \p B (both instructions).
bool dominates(const DomTree<BasicBlock *> &DT, Instruction *A,
               Instruction *B) {
  if (A->getParent() == B->getParent())
    return A->comesBefore(B);
  return DT.dominates(A->getParent(), B->getParent());
}

} // namespace

PreservedAnalyses
PartitionValueNumberingPass::run(Function &F, FunctionAnalysisManager &FAM) {
  auto &DT = FAM.getResult<DomTreeAnalysis>(F);

  // The participating instructions of the reachable blocks, in reverse
  // postorder, so that a dominating instruction comes first (section 3).
  std::vector<Instruction *> Members;
  for (BasicBlock *BB : DT.nodesInRPO())
    for (Instruction &I : *BB)
      if (participates(I))
        Members.push_back(&I);

  Partition P(Members);
#ifndef NDEBUG
  checkConsistent(P, Members);
#endif

  // Section 3: replace each member by a dominating member of its class.
  DenseMap<unsigned, SmallVector<Instruction *, 2>> Leaders;
  bool Changed = false;
  for (Instruction *I : Members) {
    SmallVector<Instruction *, 2> &L = Leaders[P.classOf(I)];
    auto It = find_if(L, [&](Instruction *A) { return dominates(DT, A, I); });
    if (It == L.end()) {
      L.push_back(I);
      continue;
    }
    (*It)->andIRFlags(I);
    I->replaceAllUsesWith(*It);
    I->eraseFromParent();
    Changed = true;
  }

#ifndef NDEBUG
  assert(!verifyFunction(F, &errs()) && "partitioning produced invalid IR");
#endif
  if (!Changed)
    return PreservedAnalyses::all();
  PreservedAnalyses PA;
  PA.preserveSet<CFGAnalyses>();
  return PA;
}

} // namespace compalgo
