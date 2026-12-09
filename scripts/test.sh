#!/bin/bash
# =============================================================================
# test.sh — yynet 单元测试构建/运行入口
#
# 目的：日常只关心某个模块时，不必把 30 个测试目标全部重编。指定测试名后
#       只构建（并运行）该目标，其余目标不受影响。
#
# 用法:
#   scripts/test.sh                     # 全量构建 + 全量 ctest
#   scripts/test.sh buffer              # 前缀匹配 test_buffer，只构建并运行它
#   scripts/test.sh tcp ping            # 多个模块
#   scripts/test.sh --list              # 列出所有测试目标
#   scripts/test.sh --build-only tcp    # 只构建不运行
#   scripts/test.sh --run-only tcp      # 只运行（假设已构建）
#
# 选项:
#   -j N / -jN      并行度（默认 nproc）
#   -B <dir>        构建目录（默认自动探测 build -> build-android-arm64 -> build-qnx-aarch64）
#   --list          列出 catch_test/test_*.cpp 对应的全部目标
#   --build-only    只构建，不运行
#   --run-only      只运行，不构建
#   -h|--help       帮助
#
# 注意：全量模式走 cmake --build <dir>（即 all，并行）；指定多个目标时
#       Unix Makefiles 会逐个 target 串行执行，所以多目标时建议改用 -G Ninja。
# =============================================================================
set -euo pipefail

_SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
_PROJ_DIR="$(cd "$_SCRIPT_DIR/.." && pwd)"
_TEST_DIR="$_PROJ_DIR/catch_test"
_BUILD_DIR=""
_JOBS="$(nproc 2>/dev/null || echo 4)"
_DO_LIST=0
_DO_BUILD=1
_DO_RUN=1
_NAMES=()

while [ $# -gt 0 ]; do
    case "$1" in
        -j)          _JOBS="$2"; shift 2 ;;
        -j*)         _JOBS="${1#-j}"; shift ;;
        -B)          _BUILD_DIR="$2"; shift 2 ;;
        --list)      _DO_LIST=1; shift ;;
        --build-only) _DO_BUILD=1; _DO_RUN=0; shift ;;
        --run-only)  _DO_BUILD=0; _DO_RUN=1; shift ;;
        -h|--help)   sed -n '2,28p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        -*)          echo "[test] ERROR: 未知选项 $1" >&2; exit 1 ;;
        *)           _NAMES+=("$1"); shift ;;
    esac
done

# ---- 目标清单：以 catch_test/test_*.cpp 为唯一事实来源 ----
_ALL_TESTS=$(cd "$_TEST_DIR" && ls test_*.cpp 2>/dev/null | sed 's/\.cpp$//' | sort)

if [ "$_DO_LIST" -eq 1 ]; then
    echo "可用测试目标（共 $(echo "$_ALL_TESTS" | wc -l) 个）:"
    echo "$_ALL_TESTS" | sed 's/^/  /'
    exit 0
fi

# ---- 构建目录探测 ----
if [ -z "$_BUILD_DIR" ]; then
    for _c in "$_PROJ_DIR/build" "$_PROJ_DIR/build-android-arm64" "$_PROJ_DIR/build-qnx-aarch64"; do
        if [ -f "$_c/CMakeCache.txt" ]; then _BUILD_DIR="$_c"; break; fi
    done
    if [ -z "$_BUILD_DIR" ]; then
        echo "[test] ERROR: 未找到已配置的构建目录，请先执行:" >&2
        echo "  cmake -S . -B build -DBUILD_TESTS=ON" >&2
        exit 1
    fi
fi
_BUILD_DIR="$(cd "$_BUILD_DIR" && pwd)"

# ---- 名称解析：精确匹配优先，否则前缀匹配 ----
_RESOLVED=()
for _n in "${_NAMES[@]+"${_NAMES[@]}"}"; do
    if echo "$_ALL_TESTS" | grep -qx "$_n"; then
        _RESOLVED+=("$_n")
    else
        if [[ "$_n" == test_* ]]; then _pat="^${_n}"; else _pat="^test_${_n}"; fi
        _hit=$(echo "$_ALL_TESTS" | grep -E "$_pat" || true)
        if [ -z "$_hit" ]; then
            echo "[test] ERROR: 没有匹配 '$_n' 的测试目标，可用 --list 查看" >&2
            exit 1
        fi
        while read -r _h; do _RESOLVED+=("$_h"); done <<< "$_hit"
    fi
done

_TARGETS=()
if [ ${#_RESOLVED[@]} -gt 0 ]; then
    while read -r _t; do _TARGETS+=("$_t"); done <<< "$(printf '%s\n' "${_RESOLVED[@]}" | sort -u)"
    echo "[test] 目标     : ${_TARGETS[*]}"
else
    echo "[test] 目标     : 全部（$(echo "$_ALL_TESTS" | wc -l) 个）"
fi
echo "[test] 构建目录 : $_BUILD_DIR"
echo "[test] 并行度   : $_JOBS"

_BUILD_ARGS=(-j "$_JOBS")
if [ ${#_TARGETS[@]} -gt 0 ]; then
    _BUILD_ARGS+=(--target "${_TARGETS[@]}")
fi

if [ "$_DO_BUILD" -eq 1 ]; then
    # 重新同步构建系统：新增/删除测试文件后 target 列表会变，
    # 直接拿旧 Makefile 执行 --target 会报 "No rule to make target"。
    # 该调用读取既有 CMakeCache，不会丢失原有的 -D 参数与 toolchain 设置。
    cmake -S "$_PROJ_DIR" -B "$_BUILD_DIR" >/dev/null 2>&1 || true
    echo "[test] 构建中 ..."
    _t0=$SECONDS
    cmake --build "$_BUILD_DIR" "${_BUILD_ARGS[@]}"
    echo "[test] 构建耗时 $((SECONDS - _t0)) s"
fi

if [ "$_DO_RUN" -eq 1 ]; then
    if [ ${#_TARGETS[@]} -gt 0 ]; then
        for _t in "${_TARGETS[@]}"; do
            # 输出目录随工程而异（bin/test、bin/catch_test、output/bin），统一查找
            _bin=$(find "$_BUILD_DIR" -maxdepth 4 -type f -name "$_t" -perm -u+x 2>/dev/null | head -1)
            if [ -z "$_bin" ]; then
                echo "[test] ERROR: 找不到可执行文件 $_t（先不加 --run-only 构建一次）" >&2
                exit 1
            fi
            echo "[test] 运行 $_t"
            "$_bin" -s -r compact || { echo "[test] FAILED: $_t (exit=$?)" >&2; exit 1; }
        done
    else
        ctest --test-dir "$_BUILD_DIR" --output-on-failure
    fi
    echo "[test] 全部通过"
fi
