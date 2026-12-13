# llvm-comp-algo

**Prepare for compiler engineering interviews by learning and practicing the
core compiler algorithms, implemented on top of LLVM.**

This repository is meant for preparing for compiler engineer interviews. It
covers the fundamentals that interviews ask about, rather than advanced
variants: depth-first orderings, dominators, SSA construction, dataflow
analyses, and more.

All the groundwork is already in place: the build, the pass plugin, the
LLVM plumbing, and the tests. You only need to study an algorithm and
understand it, then delete the code inside its implementation function and
write it again yourself. The tests tell you whether your version is right.

Each algorithm is

- **explained** in plain words in its source file: the idea, why compilers
  need it, a worked example traced by hand, and how the code works;
- **implemented simply**, as a readable pass using LLVM's real
  infrastructure (IR, CFG, pass manager), not a toy IR;
- **interview-ready**: each explanation ends with INTERVIEW NOTES, listing
  the key facts, the questions typically asked with short answers, and
  common mistakes;
- **tested** with small, hand-checked LLVM IR examples, and where LLVM
  has its own version of the algorithm, cross-checked against it.

The code favors clarity over cleverness. When a simpler technique exists, it
is the one used here, and any non-obvious line has a comment saying why.

## Algorithms

Analyses compute facts about the IR and print them; transforms change the
IR.

| Algorithm | Pass | Concepts | Source |
|---|---|---|---|
| **▸ Analyses** | | | |
| DFS orderings | `print<dfs-order>` | preorder, postorder, reverse postorder (RPO), reachability | [DFSOrder.h](include/CompAlgo/Analysis/DFSOrder.h) |
| Edge classification | `print<edge-classification>` | DFS tree; tree, back, forward and cross edges; back edges and loops | [EdgeClassification.h](include/CompAlgo/Analysis/EdgeClassification.h) |
| Strongly connected components (Tarjan) | `print<scc>` | reachability, SCCs, condensation DAG, lowlink, reverse topological order | [SCC.h](include/CompAlgo/Analysis/SCC.h) |
| Dominators, part 1: iterative dataflow | `print<dom-iterative>` | dominance, idom, dominator tree, dataflow equations, fixed-point iteration | [DominatorsIterative.h](include/CompAlgo/Analysis/DominatorsIterative.h) |
| Dominators, part 2: Cooper-Harvey-Kennedy | `print<dom-chk>` | idom as a tree, intersection by walking up the tree, RPO numbering | [DominatorsCHK.h](include/CompAlgo/Analysis/DominatorsCHK.h) |
| Dominators, part 3: the dominator tree | `print<dom-tree>` | children and levels from idoms, O(1) dominance by DFS intervals, nearest common dominator | [DomTree.h](include/CompAlgo/Analysis/DomTree.h) |
| Dominance frontiers, part 1: Cytron et al. | `print<df-cytron>` | dominance frontier, why phis go there, DF_local and DF_up, bottom-up dominator tree walk | [DominanceFrontierCytron.h](include/CompAlgo/Analysis/DominanceFrontierCytron.h) |
| Dominance frontiers, part 2: Cooper-Harvey-Kennedy | `print<df-chk>` | join points, walking up from each predecessor to the idom | [DominanceFrontierCHK.h](include/CompAlgo/Analysis/DominanceFrontierCHK.h) |
| **▸ Transforms** | | | |
| SSA construction (our mem2reg) | `ssa-construction`<br>`ssa-construction-minimal` | SSA and phis, promotable allocas, iterated dominance frontier (DF+), minimal vs pruned SSA, liveness, renaming along the dominator tree | [SSAConstruction.h](include/CompAlgo/Transforms/SSAConstruction.h) |

Planned: classic optimizations on SSA, such as GVN.

Transforms are run like any opt pass and their output is IR:

```sh
opt -load-pass-plugin=build/lib/CompAlgo.so -passes=ssa-construction -S my.ll
```

## How to study an algorithm

1. **Read** the algorithm's header in `include/CompAlgo/Analysis/` or
   `include/CompAlgo/Transforms/`. Its top comment teaches the algorithm;
   the code implements exactly that.
2. **Trace** its test in `test/Analysis/` or `test/Transforms/` by hand.
   Each test is a small function with the expected answer in its `CHECK`
   lines.
3. **Run** the pass on your own IR and compare with what you expected:
   ```sh
   opt -load-pass-plugin=build/lib/CompAlgo.so \
       -passes='print<dfs-order>' -disable-output my.ll
   ```
   To get IR from C: `clang -S -emit-llvm -O0 -Xclang -disable-O0-optnone
   my.c -o my.ll`.
4. **Practice**: delete the algorithm's body, write it again from the
   description, and run the tests. With an LLVM build that has assertions
   enabled, a wrong answer is also caught by the cross-check against LLVM's
   own implementation.

## Getting started

### Prerequisites

- An LLVM build from source, configured with `-DLLVM_ENABLE_ASSERTIONS=ON`
  (recommended, enables the cross-checks). Tested with LLVM 24 (`main`).
- CMake 3.20+, Ninja, and a C++17 compiler.

### Build and test

The project builds against an existing LLVM *build* directory; no install
is needed. Keep this project's build directory outside the repository, e.g.
next to it:

```sh
git clone https://github.com/hsmahesha/llvm-comp-algo.git
cmake -G Ninja -S llvm-comp-algo -B build \
  -DLLVM_DIR=<llvm-build>/lib/cmake/llvm \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
ninja -C build                    # builds build/lib/CompAlgo.so
ninja -C build check-compalgo     # runs all lit tests
```

To run a single test or directory, call `llvm-lit` from the LLVM build on a
source path (it does not rebuild, so run `ninja` first after C++ changes):

```sh
cd llvm-comp-algo/test/Analysis
<llvm-build>/bin/llvm-lit -sv dfs-order.ll
```

lit looks for this project's build in `build/` next to the repository; use
`--param build_dir=<dir>` or `COMPALGO_BUILD_DIR` if it is elsewhere.

## How it fits together

All algorithms are compiled into **one pass plugin**, `CompAlgo.so`, which
an unmodified upstream `opt` loads with `-load-pass-plugin`. There are no
custom driver tools. As in upstream LLVM, algorithms come in two kinds:

- **Analysis**: computes facts about the IR and never changes it (DFS
  orders, dominators, loops, dataflow). It is an analysis pass, whose
  result other passes request, plus a **printer pass** `print<...>` that
  prints the result. Tests check the printed output. Upstream example:
  `DominatorTreeAnalysis` and `print<domtree>`.
- **Transform**: changes the IR (SSA construction, GVN, dead code
  elimination). It is a pass run by name, e.g. `-passes=compalgo-gvn`.
  Tests run it with `opt -S` and check the resulting IR.

```
include/CompAlgo/Analysis/     analyses: algorithm + pass declarations, with the explanation
include/CompAlgo/Transforms/   transforms: pass declarations, with the explanation
lib/Analysis/                  analysis pass implementations
lib/Transforms/                transform pass implementations
lib/Passes.def                 list of every pass exposed to opt
lib/Plugin.cpp                 plugin entry point; registers what Passes.def lists
test/Analysis/                 lit/FileCheck tests, run through opt
test/Transforms/
```


### Where the algorithm code lives

- **Generic graph algorithms** (usable on any graph with `llvm::GraphTraits`:
  CFG, inverse CFG, dominator tree, ...), e.g. DFS, SCC, dominators: written
  as a template in the header; the `.cpp` holds only the pass wrappers.
- **IR-specific algorithms** (meaningful only on LLVM IR), e.g. SSA
  construction and transformations: implementation in the `.cpp`; the header
  declares only the passes and their result types.

## Adding an algorithm

1. Decide whether it is an analysis or a transform, then put the header in
   `include/CompAlgo/Analysis/` or `include/CompAlgo/Transforms/` and the
   source in the matching `lib/` folder. Both get the standard LLVM file
   header and license lines (copy an existing file).
2. The header's top comment teaches the algorithm: what it computes, why
   compilers need it, a worked example, how the code works, references.
3. Add the source to `lib/CMakeLists.txt` and register it in
   `lib/Passes.def`: an analysis as `FUNCTION_ANALYSIS` plus its
   `print<...>` printer as `FUNCTION_PASS`; a transform as `FUNCTION_PASS`.
4. Add tests under the matching `test/` folder covering the interesting
   shapes (loops, unreachable code, irreducible control flow, ...).
5. Follow the [LLVM Coding Standards](https://llvm.org/docs/CodingStandards.html);
   run `clang-format` on changed C++ files.

## License

Apache License v2.0 with LLVM Exceptions, the same as LLVM. See
[LICENSE](LICENSE).
