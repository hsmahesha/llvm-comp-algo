# All algorithms are built into a single pass plugin that upstream `opt`
# loads at runtime:
#   opt -load-pass-plugin=<build>/lib/CompAlgo.so -passes='print<dfs-order>' ...
#
# To add an algorithm: add its .cpp here and register its passes in Passes.def.
add_llvm_library(CompAlgo MODULE
  Plugin.cpp

  # Analyses: compute facts about the IR, never change it.
  Analysis/DFSOrder.cpp
  Analysis/DominanceFrontierCHK.cpp
  Analysis/DominanceFrontierCytron.cpp
  Analysis/DomTree.cpp
  Analysis/DominatorsCHK.cpp
  Analysis/DominatorsIterative.cpp
  Analysis/EdgeClassification.cpp
  Analysis/SCC.cpp

  # Transforms: change the IR.
  Transforms/SSAConstruction.cpp

  PLUGIN_TOOL opt
)
