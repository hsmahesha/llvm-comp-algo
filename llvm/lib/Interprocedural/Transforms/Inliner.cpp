//===- Inliner.cpp - Function inlining ------------------------------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Function inlining. The explanation is in
// include/CompAlgo/Interprocedural/Transforms/Inliner.h; the section
// numbers below refer to it.
//
//   $ opt -load-pass-plugin=CompAlgo.so -passes=simple-inline -S test.ll
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Interprocedural/Transforms/Inliner.h"
#include "CompAlgo/Foundations/Analysis/SCC.h"
#include "CompAlgo/Interprocedural/Analysis/PointsTo.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/GraphTraits.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/IR/Constants.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Module.h"
#include "llvm/Transforms/Utils/Cloning.h"
#include "llvm/Transforms/Utils/ValueMapper.h"
#include <map>
#include <vector>

#ifndef NDEBUG
#include "llvm/IR/Verifier.h"
#include "llvm/Support/raw_ostream.h"
#endif

using namespace llvm;

namespace {
/// A function of the call graph (section 4), with an edge to each function
/// it calls directly. The root is a virtual node calling every function,
/// so that one SCCInfo run reaches them all.
struct CallGraphNode {
  Function *F = nullptr;
  SmallVector<CallGraphNode *, 4> Callees;
};
} // namespace

template <> struct llvm::GraphTraits<CallGraphNode *> {
  using NodeRef = CallGraphNode *;
  using ChildIteratorType = SmallVectorImpl<CallGraphNode *>::iterator;
  static NodeRef getEntryNode(CallGraphNode *N) { return N; }
  static ChildIteratorType child_begin(NodeRef N) { return N->Callees.begin(); }
  static ChildIteratorType child_end(NodeRef N) { return N->Callees.end(); }
};

namespace compalgo {

namespace {

/// The function \p I calls directly, if it has a body and \p I is a plain
/// call.
Function *directCallee(Instruction &I) {
  auto *CI = dyn_cast<CallInst>(&I);
  Function *Callee = CI ? CI->getCalledFunction() : nullptr;
  return Callee && !Callee->isDeclaration() ? Callee : nullptr;
}

/// Section 4: the recursion groups, bottom-up.
class CallGraph {
public:
  explicit CallGraph(Module &M) {
    for (Function &F : M)
      if (!F.isDeclaration())
        Nodes[&F].F = &F;
    for (auto &[F, Node] : Nodes) {
      Root.Callees.push_back(&Node);
      for (BasicBlock &BB : *F)
        for (Instruction &I : BB)
          if (Function *Callee = directCallee(I))
            Node.Callees.push_back(&Nodes[Callee]);
    }
    SCCInfo<CallGraphNode *> Info(&Root);
    for (const auto &SCC : Info.sccs()) {
      if (SCC.front() == &Root)
        continue;
      Order.emplace_back();
      for (CallGraphNode *N : SCC) {
        Group[N->F] = Order.size() - 1;
        Order.back().push_back(N->F);
      }
    }
  }

  /// The SCCs, callees before callers.
  ArrayRef<std::vector<Function *>> bottomUp() const { return Order; }

  bool sameGroup(Function *A, Function *B) const {
    return Group.at(A) == Group.at(B);
  }

private:
  CallGraphNode Root;
  std::map<Function *, CallGraphNode> Nodes; // std::map: stable addresses.
  std::vector<std::vector<Function *>> Order;
  DenseMap<Function *, unsigned> Group;
};

unsigned sizeOf(const Function &F) {
  unsigned N = 0;
  for (const BasicBlock &BB : F)
    N += BB.size();
  return N;
}

/// Section 3.
bool shouldInline(CallInst &Call, Function &Caller, const CallGraph &CG,
                  unsigned Threshold) {
  Function *Callee = directCallee(Call);
  if (!Callee || Callee->isVarArg() || CG.sameGroup(Callee, &Caller))
    return false;
  if (Callee->hasFnAttribute(Attribute::NoInline) || Call.isNoInline())
    return false;
  for (Argument &A : Callee->args())
    if (A.hasPassPointeeByValueCopyAttr())
      return false; // byval and friends (section 6).
  if (Callee->hasFnAttribute(Attribute::AlwaysInline))
    return true;
  if (sizeOf(*Callee) <= Threshold)
    return true;
  return Callee->hasLocalLinkage() && Callee->hasOneUse();
}

/// Section 2: replaces \p Call with a copy of its callee's body.
void inlineCall(CallInst &Call) {
  Function *Callee = Call.getCalledFunction();
  BasicBlock *Before = Call.getParent();
  Function *Caller = Before->getParent();

  // a. Split after the call; Before now ends with `br %continuation`.
  BasicBlock *Continuation = Before->splitBasicBlock(
      std::next(Call.getIterator()), Callee->getName() + ".exit");

  // b. Clone the callee's blocks, between Before and the continuation, and
  // remap them: parameters to arguments, originals to clones.
  ValueToValueMapTy VMap;
  for (Argument &A : Callee->args())
    VMap[&A] = Call.getArgOperand(A.getArgNo());
  std::vector<BasicBlock *> Clones;
  for (BasicBlock &BB : *Callee) {
    BasicBlock *Clone = CloneBasicBlock(&BB, VMap, ".i", Caller);
    Clone->moveBefore(Continuation);
    VMap[&BB] = Clone;
    Clones.push_back(Clone);
  }
  for (BasicBlock *Clone : Clones)
    for (Instruction &I : *Clone)
      RemapInstruction(&I, VMap,
                       RF_NoModuleLevelChanges | RF_IgnoreMissingLocals);

  // c. Enter the copy instead of calling.
  Before->getTerminator()->eraseFromParent();
  UncondBrInst::Create(Clones.front(), Before);

  // d. Every return goes to the continuation.
  SmallVector<std::pair<Value *, BasicBlock *>, 4> Returned;
  for (BasicBlock *Clone : Clones) {
    auto *Ret = dyn_cast<ReturnInst>(Clone->getTerminator());
    if (!Ret)
      continue;
    if (Value *V = Ret->getReturnValue())
      Returned.push_back({V, Clone});
    Ret->eraseFromParent();
    UncondBrInst::Create(Continuation, Clone);
  }

  // e. The call's value: the one returned value, or a phi of them.
  if (!Call.getType()->isVoidTy()) {
    Value *Result;
    if (Returned.empty()) {
      Result = PoisonValue::get(Call.getType()); // The callee never returns.
    } else if (Returned.size() == 1) {
      Result = Returned.front().first;
    } else {
      PHINode *Phi = PHINode::Create(Call.getType(), Returned.size(), "",
                                     Continuation->begin());
      for (auto &[V, From] : Returned)
        Phi->addIncoming(V, From);
      Result = Phi;
    }
    Result->takeName(&Call);
    Call.replaceAllUsesWith(Result);
  }
  Call.eraseFromParent();

  // f. Fixed-size allocas to the caller's entry block.
  BasicBlock::iterator EntryTop = Caller->getEntryBlock().getFirstInsertionPt();
  for (Instruction &I : make_early_inc_range(*Clones.front()))
    if (auto *AI = dyn_cast<AllocaInst>(&I);
        AI && isa<ConstantInt>(AI->getArraySize()))
      AI->moveBefore(EntryTop);

#ifndef NDEBUG
  // Section 5: remapping missed nothing.
  for (BasicBlock *Clone : Clones)
    for (Instruction &I : *Clone)
      for (Value *Op : I.operands()) {
        auto *OpI = dyn_cast<Instruction>(Op);
        auto *OpA = dyn_cast<Argument>(Op);
        auto *OpB = dyn_cast<BasicBlock>(Op);
        bool FromCallee = (OpI && OpI->getFunction() == Callee) ||
                          (OpA && OpA->getParent() == Callee) ||
                          (OpB && OpB->getParent() == Callee);
        if (FromCallee) {
          errs() << "simple-inline: " << I << " still uses the callee\n";
          llvm_unreachable("remapping missed a value");
        }
      }
#endif
}

} // namespace

PreservedAnalyses SimpleInlinerPass::run(Module &M, ModuleAnalysisManager &) {
  CallGraph CG(M);
  SmallVector<Function *, 4> Inlined;
  for (const std::vector<Function *> &Group : CG.bottomUp())
    for (Function *Caller : Group) {
      // The calls as they are now (section 4: not the ones inlining adds).
      SmallVector<CallInst *, 8> Calls;
      for (BasicBlock &BB : *Caller)
        for (Instruction &I : BB)
          if (auto *CI = dyn_cast<CallInst>(&I);
              CI && shouldInline(*CI, *Caller, CG, Threshold))
            Calls.push_back(CI);
      for (CallInst *CI : Calls) {
        Inlined.push_back(CI->getCalledFunction());
        inlineCall(*CI);
      }
    }

  // Section 3: an internal function nobody calls any more is gone.
  bool Changed = !Inlined.empty();
  SmallPtrSet<Function *, 4> Deleted;
  for (Function *F : Inlined) // A function may appear more than once.
    if (!Deleted.contains(F) && F->hasLocalLinkage() && F->use_empty()) {
      Deleted.insert(F);
      F->eraseFromParent();
    }

#ifndef NDEBUG
  assert(!verifyModule(M, &errs()) && "inlining produced invalid IR");
#endif
  if (!Changed)
    return PreservedAnalyses::all();
  // New calls and values: the points-to sets must be recomputed (PointsTo.h,
  // section 7).
  PreservedAnalyses PA = PreservedAnalyses::none();
  PA.abandon<PointsToAnalysis>();
  return PA;
}

} // namespace compalgo
