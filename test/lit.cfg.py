# -*- Python -*-

import os

import lit.formats
from lit.llvm import llvm_config

config.name = "CompAlgo"
config.test_format = lit.formats.ShTest(execute_external=False)
config.suffixes = [".ll", ".c", ".cpp", ".test"]
config.excludes = ["Inputs", "CMakeLists.txt", "lit.cfg.py", "lit.site.cfg.py"]

config.test_source_root = os.path.dirname(__file__)
config.test_exec_root = os.path.join(config.compalgo_obj_root, "test")

llvm_config.use_default_substitutions()  # FileCheck, not, count, ...

# Project tools first, then upstream LLVM tools (opt, llc, ...).
tool_dirs = [config.compalgo_tools_dir, config.llvm_tools_dir]
llvm_config.add_tool_substitutions(["opt", "llc", "llvm-as", "llvm-dis"], tool_dirs)
llvm_config.with_environment("PATH", config.llvm_tools_dir, append_path=True)

# The pass plugin containing all CompAlgo passes:
#   RUN: opt -load-pass-plugin=%compalgo_plugin -passes='print<dfs-order>' ...
config.substitutions.append(
    ("%compalgo_plugin",
     os.path.join(config.compalgo_lib_dir, "CompAlgo" + config.llvm_shlib_ext)))
llvm_config.with_environment("PATH", config.compalgo_tools_dir, append_path=True)
