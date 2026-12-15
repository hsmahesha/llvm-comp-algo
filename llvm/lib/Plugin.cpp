//===- Plugin.cpp - CompAlgo pass plugin entry point ----------------------===//
//
// Part of the llvm-comp-algo project, under the Apache License v2.0 with LLVM
// Exceptions. See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Entry point of the CompAlgo pass plugin.
//
// All passes of this project are built into one shared library, CompAlgo.so,
// which an unmodified upstream `opt` loads at runtime:
//
//   opt -load-pass-plugin=CompAlgo.so -passes='print<dfs-order>' test.ll
//
// When opt loads the library it calls llvmGetPassPluginInfo() (bottom of this
// file), which hands opt the registerCallbacks() function. opt then calls it
// with its PassBuilder, and we register two kinds of callbacks:
//
//   * analysis registration - tells the analysis manager how to create each
//     of our analyses, so passes can ask for them with FAM.getResult<...>().
//   * pipeline parsing - when opt parses `-passes=...` and meets a name it
//     does not know, it asks us; we add the matching pass and return true.
//
// The list of passes itself lives in Passes.def, not here. Each time
// Passes.def is included below, FUNCTION_ANALYSIS / FUNCTION_PASS are first
// defined to produce the code needed at that spot, so every pass entry in
// Passes.def expands into that code. (This is the "X macro" pattern; upstream
// LLVM registers its own passes the same way, in PassRegistry.def.) Adding a
// pass therefore means adding one line to Passes.def and nothing here.
//
//===----------------------------------------------------------------------===//

#include "CompAlgo/Dataflow/Analysis/AvailableExprs.h"
#include "CompAlgo/Dataflow/Analysis/Liveness.h"
#include "CompAlgo/Dataflow/Analysis/ReachingDefs.h"
#include "CompAlgo/Dataflow/Analysis/VeryBusyExprs.h"
#include "CompAlgo/Dependence/Analysis/Dependences.h"
#include "CompAlgo/Dependence/Transforms/DistributionFusion.h"
#include "CompAlgo/Dependence/Transforms/LoopInterchange.h"
#include "CompAlgo/Dependence/Transforms/Unrolling.h"
#include "CompAlgo/Essentials/Analysis/NaturalLoops.h"
#include "CompAlgo/Essentials/Analysis/PostDominators.h"
#include "CompAlgo/Essentials/Transforms/CleanCFG.h"
#include "CompAlgo/Essentials/Transforms/SimpleConstProp.h"
#include "CompAlgo/Essentials/Transforms/SimpleDCE.h"
#include "CompAlgo/Foundations/Analysis/DFSOrder.h"
#include "CompAlgo/Foundations/Analysis/DefUse.h"
#include "CompAlgo/Foundations/Analysis/DomTree.h"
#include "CompAlgo/Foundations/Analysis/DominanceFrontierCHK.h"
#include "CompAlgo/Foundations/Analysis/DominanceFrontierCytron.h"
#include "CompAlgo/Foundations/Analysis/DominatorsCHK.h"
#include "CompAlgo/Foundations/Analysis/DominatorsIterative.h"
#include "CompAlgo/Foundations/Analysis/EdgeClassification.h"
#include "CompAlgo/Foundations/Analysis/SCC.h"
#include "CompAlgo/Foundations/Analysis/SSADominance.h"
#include "CompAlgo/Foundations/Transforms/CriticalEdgeSplitting.h"
#include "CompAlgo/Foundations/Transforms/SSAConstruction.h"
#include "CompAlgo/Interprocedural/Analysis/PointsTo.h"
#include "CompAlgo/Interprocedural/Transforms/Inliner.h"
#include "CompAlgo/Loops/Analysis/InductionVariables.h"
#include "CompAlgo/Loops/Transforms/LICM.h"
#include "CompAlgo/Loops/Transforms/LoopRotation.h"
#include "CompAlgo/Loops/Transforms/LoopSimplify.h"
#include "CompAlgo/Loops/Transforms/StrengthReduction.h"
#include "CompAlgo/Redundancy/Transforms/DominatorValueNumbering.h"
#include "CompAlgo/Redundancy/Transforms/LazyCodeMotion.h"
#include "CompAlgo/Redundancy/Transforms/LocalValueNumbering.h"
#include "CompAlgo/Redundancy/Transforms/PartitionValueNumbering.h"
#include "CompAlgo/Redundancy/Transforms/Peephole.h"
#include "CompAlgo/Redundancy/Transforms/Reassociation.h"
#include "CompAlgo/Sparse/Analysis/ControlDependence.h"
#include "CompAlgo/Sparse/Analysis/ValueRanges.h"
#include "CompAlgo/Sparse/Transforms/ADCE.h"
#include "CompAlgo/Sparse/Transforms/FoldRangeChecks.h"
#include "CompAlgo/Sparse/Transforms/JumpThreading.h"
#include "CompAlgo/Sparse/Transforms/SCCP.h"
#include "CompAlgo/Unimodular/Analysis/IterationSpace.h"
#include "CompAlgo/Unimodular/Transforms/UnimodularTransform.h"
#include "CompAlgo/Unimodular/Transforms/Wavefront.h"
#include "CompAlgo/Vectorization/Transforms/LoopVectorizer.h"
#include "CompAlgo/Vectorization/Transforms/SLPVectorizer.h"

#include "llvm/Passes/PassBuilder.h"
#include "llvm/Plugins/PassPlugin.h"
#include "llvm/Support/raw_ostream.h"

using namespace llvm;
using namespace compalgo;

static void registerCallbacks(PassBuilder &PB) {
  PB.registerAnalysisRegistrationCallback([](FunctionAnalysisManager &FAM) {
#define FUNCTION_ANALYSIS(NAME, CREATE_PASS)                                   \
  FAM.registerPass([] { return CREATE_PASS; });
#include "Passes.def"
  });
  PB.registerAnalysisRegistrationCallback([](ModuleAnalysisManager &MAM) {
#define MODULE_ANALYSIS(NAME, CREATE_PASS)                                     \
  MAM.registerPass([] { return CREATE_PASS; });
#include "Passes.def"
  });

  PB.registerPipelineParsingCallback(
      [](StringRef Name, FunctionPassManager &FPM,
         ArrayRef<PassBuilder::PipelineElement>) {
        // A pass with a parameter: unimodular-transform<1 0;1 1>, the
        // matrix row by row.
        if (Name.consume_front("unimodular-transform<")) {
          std::optional<IntMatrix> T;
          if (!Name.consume_back(">") || !(T = IntMatrix::parse(Name)))
            return false;
          FPM.addPass(UnimodularTransformPass(*T));
          return true;
        }
#define FUNCTION_PASS(NAME, CREATE_PASS)                                       \
  if (Name == NAME) {                                                          \
    FPM.addPass(CREATE_PASS);                                                  \
    return true;                                                               \
  }
#include "Passes.def"
        return false;
      });

  PB.registerPipelineParsingCallback(
      [](StringRef Name, ModulePassManager &MPM,
         ArrayRef<PassBuilder::PipelineElement>) {
        // A pass with a parameter: simple-inline<threshold=N>.
        if (Name.consume_front("simple-inline<threshold=")) {
          unsigned Threshold;
          if (!Name.consume_back(">") || Name.getAsInteger(10, Threshold))
            return false;
          MPM.addPass(SimpleInlinerPass(Threshold));
          return true;
        }
    // `require<NAME>` computes a module analysis, e.g. for the
    // function analyses that read it afterwards.
#define MODULE_ANALYSIS(NAME, CREATE_PASS)                                     \
  if (Name == "require<" NAME ">") {                                           \
    MPM.addPass(                                                               \
        RequireAnalysisPass<std::remove_reference_t<decltype(CREATE_PASS)>,    \
                            Module>());                                        \
    return true;                                                               \
  }
#define MODULE_PASS(NAME, CREATE_PASS)                                         \
  if (Name == NAME) {                                                          \
    MPM.addPass(CREATE_PASS);                                                  \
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
