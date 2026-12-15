//===- LoopRotation.cpp - While loops into guarded do-while loops ---------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The explanation is in include/CompAlgo/Loops/Transforms/LoopRotation.h;
// the section numbers below refer to it.
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Loops/Transforms/LoopRotation.h"
#include "CompAlgo/Essentials/Analysis/NaturalLoops.h"
#include "llvm/IR/Function.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Verifier.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/Transforms/Utils/ValueMapper.h"

using namespace llvm;

namespace compalgo {

namespace {

constexpr unsigned MaxHeaderSize = 8;

struct Shape {
  BasicBlock *Pre, *H, *Body, *Exit, *Latch;
};

/// Section 4.
std::optional<Shape> rotatable(const NaturalLoop &L) {
  Shape S;
  S.H = L.Header;
  S.Pre = L.Preheader;
  if (!S.Pre || L.Latches.size() != 1 || L.Exits.size() != 1)
    return std::nullopt;
  S.Latch = L.Latches[0];
  auto *Br = dyn_cast<CondBrInst>(S.H->getTerminator());
  if (!Br || S.Latch == S.H)
    return std::nullopt;
  BasicBlock *A = Br->getSuccessor(0), *B = Br->getSuccessor(1);
  if (L.contains(A) == L.contains(B))
    return std::nullopt; // The header does not exit.
  S.Body = L.contains(A) ? A : B;
  S.Exit = L.contains(A) ? B : A;
  if (S.Exit != L.Exits[0] || !S.Exit->getSinglePredecessor() ||
      !S.Body->getSinglePredecessor() || !S.Body->phis().empty() ||
      S.Body == S.H)
    return std::nullopt;
  unsigned Size = 0;
  for (Instruction &I : *S.H) {
    if (isa<PHINode>(I) || I.isTerminator())
      continue;
    if (++Size > MaxHeaderSize)
      return std::nullopt;
    if (auto *CB = dyn_cast<CallBase>(&I); CB && CB->cannotDuplicate())
      return std::nullopt;
  }
  for (PHINode &Phi : S.H->phis())
    if (Phi.getIncomingValueForBlock(S.Latch) == &Phi)
      return std::nullopt; // A phi that only keeps its first value.
  return S;
}

void rotate(const NaturalLoop &L, const Shape &S) {
  // Step 1: the guard, H's code with the phis' first values.
  ValueToValueMapTy VMap;
  for (PHINode &Phi : S.H->phis())
    VMap[&Phi] = Phi.getIncomingValueForBlock(S.Pre);
  Instruction *OldBr = S.Pre->getTerminator();
  for (Instruction &I : *S.H) {
    if (isa<PHINode>(I))
      continue;
    Instruction *C = I.clone();
    if (I.hasName())
      C->setName(I.getName() + ".guard");
    C->insertBefore(OldBr->getIterator());
    RemapInstruction(C, VMap, RF_IgnoreMissingLocals);
    VMap[&I] = C;
  }
  OldBr->eraseFromParent();

  // The guard's first value and H's value of everything H defines.
  auto First = [&](Value *V) -> Value * {
    auto It = VMap.find(V);
    return It == VMap.end() ? V : static_cast<Value *>(It->second);
  };
  auto Later = [&](Value *V) -> Value * {
    auto *Phi = dyn_cast<PHINode>(V);
    return Phi && Phi->getParent() == S.H
               ? Phi->getIncomingValueForBlock(S.Latch)
               : V;
  };

  // E's phis gain an entry for the guard edge.
  for (PHINode &Phi : S.Exit->phis()) {
    Value *V = Phi.getIncomingValueForBlock(S.H);
    Phi.setIncomingValue(Phi.getBasicBlockIndex(S.H), Later(V));
    Phi.addIncoming(First(V), S.Pre);
  }

  // Step 3: join the two definitions where they meet.
  SmallVector<Instruction *, 8> Defs;
  // The phis of the new header that stand for H's phis take their names.
  SmallVector<std::pair<PHINode *, std::string>, 4> Renames;
  for (Instruction &I : *S.H)
    if (!I.isTerminator())
      Defs.push_back(&I);
  for (Instruction *V : Defs) {
    PHINode *AtBody = nullptr, *AtExit = nullptr;
    auto Join = [&](PHINode *&P, BasicBlock *BB) {
      if (!P) {
        P = PHINode::Create(V->getType(), 2,
                            V->getName() + (BB == S.Exit ? ".exit" : ".body"));
        P->insertBefore(BB->begin());
        P->addIncoming(First(V), S.Pre);
        P->addIncoming(Later(V), S.H);
      }
      return P;
    };
    for (Use &U : make_early_inc_range(V->uses())) {
      auto *User = cast<Instruction>(U.getUser());
      BasicBlock *UB = User->getParent();
      if (UB == S.H || User == AtBody || User == AtExit)
        continue;
      if (auto *Phi = dyn_cast<PHINode>(User))
        UB = Phi->getIncomingBlock(U);
      if (UB == S.H && isa<PHINode>(User))
        continue; // The latch values of H's phis, and E's phis: done.
      U.set(L.contains(UB) ? Join(AtBody, S.Body) : Join(AtExit, S.Exit));
    }
    if (AtBody && isa<PHINode>(V))
      Renames.push_back({AtBody, V->getName().str()});
  }

  // Step 2: H is entered only from L; its phis are their latch values.
  for (PHINode &Phi : make_early_inc_range(S.H->phis())) {
    Phi.replaceAllUsesWith(Later(&Phi));
    Phi.eraseFromParent();
  }
  for (auto &[Phi, Name] : Renames)
    Phi->setName(Name);
}

} // namespace

PreservedAnalyses LoopRotationPass::run(Function &F,
                                        FunctionAnalysisManager &FAM) {
  bool Changed = false;
  // Rotate one loop at a time, finding the loops again after each.
  for (;;) {
    const NaturalLoops &NL = FAM.getResult<NaturalLoopsAnalysis>(F);
    const NaturalLoop *Found = nullptr;
    std::optional<Shape> S;
    for (const NaturalLoop &L : NL.loops())
      if ((S = rotatable(L))) {
        Found = &L;
        break;
      }
    if (!Found)
      break;
    rotate(*Found, *S);
    FAM.invalidate(F, PreservedAnalyses::none());
    Changed = true;
  }
  if (!Changed)
    return PreservedAnalyses::all();
  assert(!verifyFunction(F, &errs()) && "rotate-loops broke the IR");
  return PreservedAnalyses::none();
}

} // namespace compalgo
