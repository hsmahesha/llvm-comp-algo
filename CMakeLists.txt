cmake_minimum_required(VERSION 3.20)

project(CompAlgo LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17 CACHE STRING "C++ standard to conform to")
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

#===------------------------------------------------------------------------===#
# Locate the upstream LLVM build.
#
# Point LLVM_DIR at <llvm-build>/lib/cmake/llvm, e.g.
#   cmake -G Ninja -S . -B ../build \
#     -DLLVM_DIR=/home/hsm/workspace/llvm/release/build/lib/cmake/llvm
#===------------------------------------------------------------------------===#
find_package(LLVM REQUIRED CONFIG)

message(STATUS "Found LLVM ${LLVM_PACKAGE_VERSION}")
message(STATUS "Using LLVMConfig.cmake in: ${LLVM_DIR}")

list(APPEND CMAKE_MODULE_PATH "${LLVM_CMAKE_DIR}")

# Place our binaries/libraries in the usual LLVM-style locations.
set(LLVM_RUNTIME_OUTPUT_INTDIR ${CMAKE_BINARY_DIR}/bin)
set(LLVM_LIBRARY_OUTPUT_INTDIR ${CMAKE_BINARY_DIR}/lib)

include(AddLLVM)
include(HandleLLVMOptions) # Matches RTTI/EH/assertion settings of the LLVM build.

include_directories(${LLVM_INCLUDE_DIRS})
separate_arguments(LLVM_DEFINITIONS_LIST NATIVE_COMMAND ${LLVM_DEFINITIONS})
add_definitions(${LLVM_DEFINITIONS_LIST})
link_directories(${LLVM_BUILD_LIBRARY_DIR})

#===------------------------------------------------------------------------===#
# Project settings.
#===------------------------------------------------------------------------===#
set(COMPALGO_SOURCE_DIR ${CMAKE_CURRENT_SOURCE_DIR})
set(COMPALGO_BINARY_DIR ${CMAKE_CURRENT_BINARY_DIR})
set(COMPALGO_TOOLS_DIR  ${CMAKE_BINARY_DIR}/bin)
set(COMPALGO_LIB_DIR    ${CMAKE_BINARY_DIR}/lib)

include_directories(${COMPALGO_SOURCE_DIR}/include)
include_directories(${COMPALGO_BINARY_DIR}/include)

# Use the lit driver from the LLVM build tree.
set(LLVM_EXTERNAL_LIT "${LLVM_TOOLS_BINARY_DIR}/llvm-lit" CACHE STRING "Command used to spawn lit")
set(LLVM_LIT_ARGS "-sv" CACHE STRING "Default options for lit")

add_subdirectory(lib)
add_subdirectory(test)
