# llvm-comp-algo

Out-of-tree LLVM project for implementing core compiler algorithms
(dominators, SSA construction, ...) on top of LLVM infrastructure.

## Build

```sh
cmake -G Ninja -S . -B ../build \
  -DLLVM_DIR=/home/hsm/workspace/llvm/release/build/lib/cmake/llvm \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
ninja -C ../build
ninja -C ../build check-compalgo   # lit tests
```

Single test or directory, from anywhere in the source tree (`llvm-lit` does
not rebuild, so run `ninja` first after C++ changes):

```sh
cd test/GraphAlgorithms
/home/hsm/workspace/llvm/release/build/bin/llvm-lit -sv dfs-order.ll
```

The build directory defaults to `../build` next to the repo; override with
`--param build_dir=<dir>` or `COMPALGO_BUILD_DIR`.

## Usage

Everything is built into one pass plugin, `CompAlgo.so`, that upstream `opt`
loads. Each algorithm is an analysis plus a `print<...>` pass:

```sh
opt -load-pass-plugin=../build/lib/CompAlgo.so \
    -passes='print<dfs-order>' -disable-output foo.ll
```

## Layout

- `include/CompAlgo/<Area>/` – headers (generic algorithms + pass declarations)
- `lib/<Area>/`              – pass implementations
- `lib/Passes.def`           – registry of all passes exposed to `opt`
- `lib/Plugin.cpp`           – plugin entry point
- `test/<Area>/`             – lit/FileCheck tests driven by `opt`

## Adding an algorithm

1. Header in `include/CompAlgo/<Area>/`, source in `lib/<Area>/`.
2. Add the source to `lib/CMakeLists.txt`.
3. Register its analysis/printer in `lib/Passes.def`.
4. Add a test under `test/<Area>/`.

### Where the algorithm code lives

- **Generic graph algorithms** (reusable on any `llvm::GraphTraits` graph:
  CFG, inverse CFG, dominator tree, ...), e.g. DFS, SCC, dominators: written
  as a template in the header; the `.cpp` holds only the analysis/printer
  pass wrappers.
- **IR-specific algorithms** (meaningful only on LLVM IR), e.g. SSA
  construction and transformations: implementation in the `.cpp`; the header
  declares only the passes and their result types.

## Passes

| Pass                | Area            | What it computes                         |
|---------------------|-----------------|------------------------------------------|
| `print<dfs-order>`  | GraphAlgorithms | DFS preorder, postorder, reverse postorder |
