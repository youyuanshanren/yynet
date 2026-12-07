#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
批量代码格式化脚本（yynet 专用）。

规则（与 yytools 一致）：
1. C/C++ 代码：只格式化 libyynet 目录下的代码（include / src / platform），
   使用 tools/.clang-format 配置；只处理 .h / .hpp / .hh / .hxx / .c / .cc / .cpp / .cxx
2. CMake 代码：遍历工程内全部 CMakeLists.txt 与 .cmake 文件（排除 third_party、
   build 目录），使用 tools/cmake-format.json 配置
3. 两类格式化均排除第三方代码与构建产物目录，避免遍历无关文件。
"""

import os
import subprocess
import sys

ROOT = "/mnt/hdd_data/05-git/yynet"

# clang-format 可执行文件：优先用 tools/clang-format.exe（Windows 自带），否则用 PATH 中的
CF_EXE = os.path.join(ROOT, "tools", "clang-format.exe")
if not os.path.exists(CF_EXE):
    CF_EXE = "clang-format"

C_CXX_EXTS = {".h", ".hpp", ".hh", ".hxx", ".c", ".cc", ".cpp", ".cxx"}
CMAKELISTS = {"CMakeLists.txt", "*.cmake"}

# CMake 文件根目录：顶层 + 各子目录（排除 third_party 与构建产物）
CMAKE_ROOTS = [ROOT]

# 需要排除的目录名（第三方、构建产物、缓存等）
EXCLUDE_DIR_NAMES = {
    "third_party",
    "build", "build-android-arm64", "build-qnx-aarch64", "build-win-x64",
    "dist", "backup", ".git", ".cache", "catch_test/catch",
}


def iter_files_by_ext(roots, exts):
    for root in roots:
        for dirpath, dirnames, filenames in os.walk(root):
            dirnames[:] = [d for d in dirnames if d not in EXCLUDE_DIR_NAMES]
            for fn in filenames:
                if os.path.splitext(fn)[1] in exts:
                    yield os.path.join(dirpath, fn)


def iter_cmake_files(roots):
    for root in roots:
        for dirpath, dirnames, filenames in os.walk(root):
            dirnames[:] = [d for d in dirnames if d not in EXCLUDE_DIR_NAMES]
            for fn in filenames:
                if fn == "CMakeLists.txt" or fn.endswith(".cmake"):
                    yield os.path.join(dirpath, fn)


def run_clang_format(files):
    if not files:
        return
    cf = CF_EXE if CF_EXE else "clang-format"
    cmd = [cf, "-i", "--style=file"] + files
    subprocess.run(cmd, check=False)


def run_cmake_format(files):
    if not files:
        return
    cfg = os.path.join(ROOT, "tools", "cmake-format.json")
    for f in files:
        subprocess.run(["cmake-format", "-c", cfg, "-i", f], check=False)


def main():
    # 1) C/C++：libyynet 目录下的代码
    cxx_files = list(iter_files_by_ext([os.path.join(ROOT, "libyynet")], C_CXX_EXTS))
    print(f"[format_all] C/C++ files: {len(cxx_files)}")
    run_clang_format(cxx_files)

    # 2) CMake：工程内全部 CMakeLists.txt 与 .cmake（排除第三方/构建目录）
    cmake_files = list(iter_cmake_files(CMAKE_ROOTS))
    print(f"[format_all] CMake files: {len(cmake_files)}")
    run_cmake_format(cmake_files)

    print("[format_all] done.")


if __name__ == "__main__":
    sys.exit(main())
