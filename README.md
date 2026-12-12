# llvm-comp-algo

**Learn and practice core compiler algorithms by implementing them on top of
LLVM.**

What LeetCode is for data structures and algorithms, this repository aims to
be for compiler algorithms: depth-first orderings, dominators, SSA
construction, dataflow analyses, and more. Each algorithm is

- **explained** in plain words in its source file: the idea, why compilers
  need it, a worked example traced by hand, and how the code works;
- **implemented simply**, as a readable pass using LLVM's real
  infrastructure (IR, CFG, pass manager), not a toy IR;
- **tested** with small, hand-checked LLVM IR examples, and where LLVM
  has its own version of the algorithm, cross-checked against it.

The code favors clarity over cleverness. When a simpler technique exists, it
is the one used here, and any non-obvious line has a comment saying why.

## Algorithms

| Algorithm | Pass | Concepts | Source |
|---|---|---|---|
| DFS orderings | `print<dfs-order>` | preorder, postorder, reverse postorder (RPO), reachability | [DFSOrder.h](include/CompAlgo/GraphAlgorithms/DFSOrder.h) |

Planned next: edge classification (back edges), strongly connected
components, dominators, dominance frontiers, SSA construction.

## How to study an algorithm

1. **Read** the header in `include/CompAlgo/<Area>/`. Its top comment
   teaches the algorithm; the code below it implements exactly that.
2. **Trace** a test from `test/<Area>/` by hand. Each test is a small
   function with the expected answer in its `CHECK` lines.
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
cd llvm-comp-algo/test/GraphAlgorithms
<llvm-build>/bin/llvm-lit -sv dfs-order.ll
```

lit looks for this project's build in `build/` next to the repository; use
`--param build_dir=<dir>` or `COMPALGO_BUILD_DIR` if it is elsewhere.

## How it fits together

All algorithms are compiled into **one pass plugin**, `CompAlgo.so`, which
an unmodified upstream `opt` loads with `-load-pass-plugin`. There are no
custom driver tools. Each algorithm is an **analysis** (computes a result
other passes can ask for) plus a **printer pass** `print<...>` (prints the
result, which is what the tests check). This mirrors upstream LLVM, e.g.
`DominatorTreeAnalysis` and `print<domtree>`.

```
include/CompAlgo/<Area>/   algorithm + pass declarations, with the explanation
lib/<Area>/                pass implementations
lib/Passes.def             list of every pass exposed to opt
lib/Plugin.cpp             plugin entry point; registers what Passes.def lists
test/<Area>/               lit/FileCheck tests, run through opt
```

`<Area>` groups related algorithms; `GraphAlgorithms` is the first.

### Where the algorithm code lives

- **Generic graph algorithms** (usable on any graph with `llvm::GraphTraits`:
  CFG, inverse CFG, dominator tree, ...), e.g. DFS, SCC, dominators: written
  as a template in the header; the `.cpp` holds only the pass wrappers.
- **IR-specific algorithms** (meaningful only on LLVM IR), e.g. SSA
  construction and transformations: implementation in the `.cpp`; the header
  declares only the passes and their result types.

## Adding an algorithm

1. Header in `include/CompAlgo/<Area>/`, source in `lib/<Area>/`, both with
   the standard LLVM file header and license lines (copy an existing file).
2. The header's top comment teaches the algorithm: what it computes, why
   compilers need it, a worked example, how the code works, references.
3. Add the source to `lib/CMakeLists.txt` and register the analysis and
   printer in `lib/Passes.def`.
4. Add tests under `test/<Area>/` covering the interesting shapes (loops,
   unreachable code, irreducible control flow, ...).
5. Follow the [LLVM Coding Standards](https://llvm.org/docs/CodingStandards.html);
   run `clang-format` on changed C++ files.

## License

Apache License v2.0 with LLVM Exceptions, the same as LLVM. See
[LICENSE](LICENSE).
