//===- DFSOrder.cpp - Depth-first search orderings ------------------------===//

#include "CompAlgo/GraphAlgorithms/DFSOrder.h"

#include "llvm/ADT/PostOrderIterator.h"
#include "llvm/IR/CFG.h"
#include "llvm/IR/Function.h"
#include "llvm/Support/raw_ostream.h"

using namespace llvm;

namespace compalgo {

AnalysisKey DFSOrderAnalysis::Key;

DFSOrderAnalysis::Result DFSOrderAnalysis::run(Function &F,
                                               FunctionAnalysisManager &) {
  Result R(&F);
  // Cross-check against LLVM's own post-order traversal in assertion builds.
  assert(equal(R.postorder(), post_order(&F)) &&
         "DFSOrder disagrees with llvm::post_order");
  return R;
}

template <typename RangeT>
static void printBlocks(raw_ostream &OS, StringRef Label, RangeT &&Blocks) {
  OS << "  " << Label << ":";
  for (const BasicBlock *BB : Blocks) {
    OS << ' ';
    BB->printAsOperand(OS, /*PrintType=*/false);
  }
  OS << '\n';
}

PreservedAnalyses DFSOrderPrinterPass::run(Function &F,
                                           FunctionAnalysisManager &FAM) {
  if (F.isDeclaration())
    return PreservedAnalyses::all();

  auto &DFS = FAM.getResult<DFSOrderAnalysis>(F);
  OS << "DFS orderings for function '" << F.getName() << "':\n";
  printBlocks(OS, "preorder", DFS.preorder());
  printBlocks(OS, "postorder", DFS.postorder());
  printBlocks(OS, "rpo", DFS.rpo());

  SmallVector<BasicBlock *> Unreachable;
  for (BasicBlock &BB : F)
    if (!DFS.isReachable(&BB))
      Unreachable.push_back(&BB);
  if (!Unreachable.empty())
    printBlocks(OS, "unreachable", Unreachable);
  return PreservedAnalyses::all();
}

} // namespace compalgo
