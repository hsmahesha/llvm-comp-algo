# All algorithms are built into a single pass plugin that upstream `opt`
# loads at runtime:
#   opt -load-pass-plugin=<build>/lib/CompAlgo.so -passes='print<dfs-order>' ...
#
# Algorithms are grouped into layers, from foundations upward; each layer
# builds only on the layers before it. To add an algorithm: add its .cpp here
# under its layer and register its passes in Passes.def.
add_llvm_library(CompAlgo MODULE
  Plugin.cpp

  # Layer 0, Foundations.
  # Analyses: compute facts about the IR, never change it.
  Foundations/Analysis/DefUse.cpp
  Foundations/Analysis/DFSOrder.cpp
  Foundations/Analysis/DominanceFrontierCHK.cpp
  Foundations/Analysis/DominanceFrontierCytron.cpp
  Foundations/Analysis/DomTree.cpp
  Foundations/Analysis/DominatorsCHK.cpp
  Foundations/Analysis/DominatorsIterative.cpp
  Foundations/Analysis/EdgeClassification.cpp
  Foundations/Analysis/SCC.cpp
  Foundations/Analysis/SSADominance.cpp

  # Transforms: change the IR.
  Foundations/Transforms/CriticalEdgeSplitting.cpp
  Foundations/Transforms/SSAConstruction.cpp

  # Layer 1, Essentials.
  Essentials/Analysis/NaturalLoops.cpp
  Essentials/Analysis/PostDominators.cpp

  # Transforms.
  Essentials/Transforms/CleanCFG.cpp
  Essentials/Transforms/SimpleConstProp.cpp
  Essentials/Transforms/SimpleDCE.cpp

  # Layer 2, Dataflow.
  Dataflow/Analysis/AvailableExprs.cpp
  Dataflow/Analysis/DataflowFramework.cpp
  Dataflow/Analysis/Expressions.cpp
  Dataflow/Analysis/Liveness.cpp
  Dataflow/Analysis/ReachingDefs.cpp
  Dataflow/Analysis/VeryBusyExprs.cpp

  # Layer 3, Sparse.
  Sparse/Analysis/ControlDependence.cpp
  Sparse/Analysis/ValueRanges.cpp

  # Transforms.
  Sparse/Transforms/ADCE.cpp
  Sparse/Transforms/FoldRangeChecks.cpp
  Sparse/Transforms/JumpThreading.cpp
  Sparse/Transforms/SCCP.cpp

  # Layer 4, Redundancy.
  Redundancy/Transforms/ValueNumbering.cpp
  Redundancy/Transforms/LocalValueNumbering.cpp
  Redundancy/Transforms/DominatorValueNumbering.cpp
  Redundancy/Transforms/LazyCodeMotion.cpp
  Redundancy/Transforms/PartitionValueNumbering.cpp
  Redundancy/Transforms/Peephole.cpp
  Redundancy/Transforms/Reassociation.cpp

  # Layer 5, Loops.
  Loops/Analysis/InductionVariables.cpp
  Loops/Transforms/LICM.cpp
  Loops/Transforms/LoopRotation.cpp
  Loops/Transforms/LoopSimplify.cpp
  Loops/Transforms/StrengthReduction.cpp

  # Layer 6, Interprocedural.
  Interprocedural/Analysis/PointsTo.cpp
  Interprocedural/Transforms/Inliner.cpp

  # Layer 7, Dependence.
  Dependence/Analysis/Dependences.cpp
  Dependence/Transforms/DistributionFusion.cpp
  Dependence/Transforms/LoopInterchange.cpp
  Dependence/Transforms/Unrolling.cpp

  # Layer 8, Vectorization.
  Vectorization/Transforms/LoopVectorizer.cpp
  Vectorization/Transforms/SLPVectorizer.cpp

  # Layer 9, Unimodular.
  Unimodular/Analysis/IntMatrix.cpp
  Unimodular/Analysis/IterationSpace.cpp
  Unimodular/Transforms/UnimodularTransform.cpp
  Unimodular/Transforms/Wavefront.cpp

  PLUGIN_TOOL opt
)
