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

## Layout

- `include/CompAlgo/` – public headers
- `lib/`              – algorithm libraries
- `tools/`            – driver tools
- `test/`             – lit/FileCheck regression tests
