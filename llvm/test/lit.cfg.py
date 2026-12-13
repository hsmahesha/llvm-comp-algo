# -*- Python -*-

import os

import lit.formats

# Running lit on a source-tree path (e.g. `llvm-lit dfs-order.ll` from inside
# test/) finds this file without the generated site config. In that case load
# the site config from the build directory; it re-enters this file with the
# build settings in place. The build directory defaults to the sibling
# `build/` of the repo and can be overridden with
# `llvm-lit --param build_dir=<dir>` or COMPALGO_BUILD_DIR.
if not hasattr(config, "compalgo_obj_root"):
    # This file is <repo>/llvm/test/lit.cfg.py.
    repo_root = os.path.dirname(
        os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    build_dir = (
        lit_config.params.get("build_dir")
        or os.environ.get("COMPALGO_BUILD_DIR")
        or os.path.join(os.path.dirname(repo_root), "build")
    )
    site_cfg = os.path.join(os.path.abspath(build_dir), "test", "lit.site.cfg.py")
    if not os.path.isfile(site_cfg):
        lit_config.fatal(
            f"cannot find {site_cfg}; configure the project first or pass "
            "--param build_dir=<build dir>"
        )
    lit_config.load_config(config, site_cfg)
    raise SystemExit  # Configuration already completed by the site config.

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
