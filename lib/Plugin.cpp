//===- Plugin.cpp - CompAlgo pass plugin entry point ----------------------===//
//
// Registers every analysis/pass listed in Passes.def with the new pass manager
// so that they can be used from `opt -passes=...`.
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/GraphAlgorithms/DFSOrder.h"

#include "llvm/Passes/PassBuilder.h"
#include "llvm/Plugins/PassPlugin.h"
#include "llvm/Support/raw_ostream.h"

using namespace llvm;
using namespace compalgo;

static void registerCallbacks(PassBuilder &PB) {
  PB.registerAnalysisRegistrationCallback(
      [](FunctionAnalysisManager &FAM) {
#define FUNCTION_ANALYSIS(NAME, CREATE_PASS)                                   \
  FAM.registerPass([] { return CREATE_PASS; });
#include "Passes.def"
      });

  PB.registerPipelineParsingCallback(
      [](StringRef Name, FunctionPassManager &FPM,
         ArrayRef<PassBuilder::PipelineElement>) {
#define FUNCTION_PASS(NAME, CREATE_PASS)                                       \
  if (Name == NAME) {                                                          \
    FPM.addPass(CREATE_PASS);                                                  \
    return true;                                                               \
  }
#include "Passes.def"
        return false;
      });
}

extern "C" LLVM_ATTRIBUTE_WEAK PassPluginLibraryInfo llvmGetPassPluginInfo() {
  return {LLVM_PLUGIN_API_VERSION, "CompAlgo", LLVM_VERSION_STRING,
          registerCallbacks};
}
