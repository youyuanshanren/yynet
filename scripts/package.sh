#!/bin/bash
# =============================================================================
# package.sh — yynet 预编译产物打包脚本（用法与 yytools 一致）
#
# 产出目录结构：
#   <dist>/yynet/
#   ├── CMakeLists.txt            集成包入口（include cmake/yynet/yynetConfig.cmake）
#   ├── README.md                 集成包说明
#   ├── LICENSE                   许可证（随包分发）
#   ├── MANIFEST.txt              来源 commit + sha256 清单（自动生成）
#   ├── include/yynet/            头文件
#   ├── lib/<platform>/           libyynet.a + libyynet.so（两种链接模式）
#   └── cmake/yynet/              find_package(yynet) 配置 + 构建特性清单
#
# 注：Windows 预编译包暂不支持（TODO：msvc/ygw 产物收集与 .lib/.dll 打包；
# 可用 scripts/build_win.bat 手工构建后自行集成）。
#
# 用法:
#   scripts/package.sh                      # 只打包 linux-x64（默认）
#   scripts/package.sh --platform linux-x64 --platform android-arm64 \
#                      --platform qnx-aarch64
#   scripts/package.sh --clean [dist_dir]   # 清空目标目录后重新打包
#
# 选项:
#   --platform P    重复指定: linux-x64 | android-arm64 | qnx-aarch64
#   --clean         打包前清空输出目录
#   -h|--help       帮助
#
# 环境变量（可选）:
#   ANDROID_NDK         Android NDK 路径
#   ANDROID_PLATFORM    android-api（默认 android-28）
#   HQX_TOOLCHAIN_PATH  QNX SDP 路径
#   YYNET_QNX_TOOLCHAIN QNX aarch64 工具链文件（默认本仓 cmake/qnx-aarch64.toolchain.cmake）
# =============================================================================
set -euo pipefail

_SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
_PROJ_DIR="$(cd "$_SCRIPT_DIR/.." && pwd)"
_DIST_DIR="$_PROJ_DIR/dist/yynet"
: "${HQX_TOOLCHAIN_PATH:=/mnt/hdd_data/03-Project/00-toolchain/qnx710_hqx4560_es11}"
: "${ANDROID_PLATFORM:=android-28}"
: "${ANDROID_NDK:=/home/wangyongliang/android/ndk/android-ndk-r27d}"
: "${YYNET_QNX_TOOLCHAIN:=$_PROJ_DIR/cmake/qnx-aarch64.toolchain.cmake}"

_PLATFORMS=()
_DO_CLEAN=0
while [ $# -gt 0 ]; do
    case "$1" in
        --platform) _PLATFORMS+=("$2"); shift 2 ;;
        --clean)    _DO_CLEAN=1; shift ;;
        -h|--help)  sed -n '2,32p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *)          _DIST_DIR="$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"; shift ;;
    esac
done
[ ${#_PLATFORMS[@]} -eq 0 ] && _PLATFORMS=(linux-x64)

for _p in "${_PLATFORMS[@]}"; do
    case "$_p" in
        linux-x64|android-arm64|qnx-aarch64) ;;
        *) echo "[pkg] ERROR: 未知平台: $_p" >&2; exit 1 ;;
    esac
done

echo "[pkg] 项目   : $_PROJ_DIR"
echo "[pkg] 输出   : $_DIST_DIR"
echo "[pkg] 平台   : ${_PLATFORMS[*]}"

[ "$_DO_CLEAN" = "1" ] && {
    echo "[pkg] 清理 $_DIST_DIR 与 build-pkg ..."
    rm -rf "$_DIST_DIR" "$_PROJ_DIR/build-pkg" # 9.9：同时清理构建目录，避免旧缓存混入
}
mkdir -p "$_DIST_DIR"

_SRC_COMMIT="$(git -C "$_PROJ_DIR" rev-parse HEAD 2>/dev/null || echo unknown)"
_SRC_DESC="$(git -C "$_PROJ_DIR" log -1 --pretty=%s 2>/dev/null || echo unknown)"
_VERSION="$(grep -m1 -A5 '^project(' "$_PROJ_DIR/CMakeLists.txt" | sed -n 's/.*VERSION[[:space:]]*\([0-9.]*\).*/\1/p' | head -1)"

# 通用构建（YYNET_BUILD_SHARED: ON=动态 / OFF=静态）
_build() {
    local _platform="$1" _bdir="$2" _shared="$3"; shift 3
    echo "[pkg] configure $_platform ($_shared) -> $_bdir"
    rm -rf "$_bdir" # 9.9：全新配置，防止旧 CMakeCache/旧产物混入
    cmake -S "$_PROJ_DIR" -B "$_bdir" \
        -DCMAKE_BUILD_TYPE=Release \
        -DYYNET_BUILD_SHARED="$_shared" \
        -DBUILD_DEMO=OFF -DBUILD_TESTS=OFF \
        "$@" || { echo "[pkg] ERROR: cmake 配置失败" >&2; exit 1; }
    cmake --build "$_bdir" -j"$(nproc)" || { echo "[pkg] ERROR: 编译失败" >&2; exit 1; }
}

# 收集产物到 dist/lib/<platform>（shared 出 .so，static 出 .a）
_collect() {
    local _platform="$1" _bdir="$2"
    local _libdir="$_DIST_DIR/lib/$_platform"
    mkdir -p "$_libdir"
    # 9.9：find -exec cp 无法感知"没有匹配文件"（find 恒返回 0），改用
    # NUL 分隔遍历 + 产物存在性兜底检查
    local _found=0
    while IFS= read -r -d '' _f; do
        cp -f "$_f" "$_libdir/"
        _found=1
    done < <(find "$_bdir" \( -name "libyynet.a" -o -name "libyynet.so" \) -type f -print0)
    if [ "$_found" != "1" ]; then
        echo "[pkg] ERROR: $_bdir 下未找到 libyynet.a / libyynet.so 构建产物" >&2
        exit 1
    fi
    ls -l "$_libdir"
}

# ------------------------------- linux-x64 ----------------------------------
_pkg_linux() {
    local _broot="$_PROJ_DIR/build-pkg/linux-x64"
    _build linux-x64 "$_broot/shared" ON
    _build linux-x64 "$_broot/static" OFF
    _collect linux-x64 "$_broot/shared"
    _collect linux-x64 "$_broot/static"
}

# ------------------------------ android-arm64 -------------------------------
_pkg_android() {
    [ -f "$ANDROID_NDK/build/cmake/android.toolchain.cmake" ] || {
        echo "[pkg] ERROR: 缺 $ANDROID_NDK/build/cmake/android.toolchain.cmake" >&2; exit 1; }
    local _broot="$_PROJ_DIR/build-pkg/android-arm64"
    _build android-arm64 "$_broot/shared" ON \
        -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK/build/cmake/android.toolchain.cmake" \
        -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM="$ANDROID_PLATFORM"
    _build android-arm64 "$_broot/static" OFF \
        -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK/build/cmake/android.toolchain.cmake" \
        -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM="$ANDROID_PLATFORM" \
        -DCMAKE_POSITION_INDEPENDENT_CODE=ON
    _collect android-arm64 "$_broot/shared"
    _collect android-arm64 "$_broot/static"
}

# ------------------------------- qnx-aarch64 --------------------------------
_pkg_qnx() {
    [ -f "$HQX_TOOLCHAIN_PATH/qnxsdp-env.sh" ] || {
        echo "[pkg] ERROR: qnxsdp-env.sh 不存在: $HQX_TOOLCHAIN_PATH" >&2; exit 1; }
    [ -f "$YYNET_QNX_TOOLCHAIN" ] || {
        echo "[pkg] ERROR: QNX 工具链文件不存在: $YYNET_QNX_TOOLCHAIN" >&2; exit 1; }
    # shellcheck disable=SC1091
    source "$HQX_TOOLCHAIN_PATH/qnxsdp-env.sh"
    local _broot="$_PROJ_DIR/build-pkg/qnx-aarch64"
    _build qnx-aarch64 "$_broot/shared" ON \
        -DCMAKE_TOOLCHAIN_FILE="$YYNET_QNX_TOOLCHAIN"
    _build qnx-aarch64 "$_broot/static" OFF \
        -DCMAKE_TOOLCHAIN_FILE="$YYNET_QNX_TOOLCHAIN" -DCMAKE_POSITION_INDEPENDENT_CODE=ON
    _collect qnx-aarch64 "$_broot/shared"
    _collect qnx-aarch64 "$_broot/static"
}

# ------------------------------ 主流程 ---------------------------------------
for _p in "${_PLATFORMS[@]}"; do
    case "$_p" in
        linux-x64)     _pkg_linux ;;
        android-arm64) _pkg_android ;;
        qnx-aarch64)   _pkg_qnx ;;
    esac
done

# ---- 头文件（刷新拷贝，与最新代码一致）----
# 注：QNX 包同样保留 ssh.h——配合 CMake 全平台编译 ssh.cpp（无 libssh2 时
# 自动走 YYNET_HAVE_SSH stub），QNX 上 SSH 接口有实现（立即返回失败），
# 不再出现"只有头文件、一调用就链接失败"的问题（8.4）。
echo "[pkg] 同步头文件 ..."
rm -rf "$_DIST_DIR/include"
mkdir -p "$_DIST_DIR/include"
cp -a "$_PROJ_DIR/libyynet/include/yynet" "$_DIST_DIR/include/"

# ---- 集成包配置（CMakeLists / README / find_package 配置 / LICENSE）----
echo "[pkg] 同步集成包配置 ..."
cp "$_SCRIPT_DIR/pkg/CMakeLists.txt" "$_DIST_DIR/"
cp "$_SCRIPT_DIR/pkg/README.md" "$_DIST_DIR/"
if [ -f "$_PROJ_DIR/LICENSE" ]; then
    cp "$_PROJ_DIR/LICENSE" "$_DIST_DIR/" # 9.9：随包分发许可证
fi
mkdir -p "$_DIST_DIR/cmake/yynet"
sed "s/set(YYNET_VERSION \"[0-9.]*\")/set(YYNET_VERSION \"$_VERSION\")/" \
    "$_SCRIPT_DIR/pkg/yynetConfig.cmake" > "$_DIST_DIR/cmake/yynet/yynetConfig.cmake"
# 9.9：校验版本号替换成功（模板占位为 0.0.0，替换失败立即报错，不再静默 1.0.0）
if ! grep -q "set(YYNET_VERSION \"$_VERSION\")" "$_DIST_DIR/cmake/yynet/yynetConfig.cmake"; then
    echo "[pkg] ERROR: 包配置版本号写入失败（工程版本: $_VERSION）" >&2
    exit 1
fi

# ---- 构建特性清单（供 yynetConfig.cmake 回填 PUBLIC 宏与第三方依赖，9.4）----
for _p in "${_PLATFORMS[@]}"; do
    local_feature="$_PROJ_DIR/build-pkg/$_p/static/yynet_features.cmake"
    if [ -f "$local_feature" ]; then
        cp "$local_feature" "$_DIST_DIR/cmake/yynet/yynet_features.cmake"
        break
    fi
done
if [ ! -f "$_DIST_DIR/cmake/yynet/yynet_features.cmake" ]; then
    echo "[pkg] WARNING: 未找到 yynet_features.cmake，包配置将按消费机探测结果推断依赖" >&2
fi

# ---- MANIFEST.txt（来源 commit + sha256）----
echo "[pkg] 生成 MANIFEST.txt ..."
{
    echo "# yynet 预编译产物清单（本文件用于校验产物来源，更新库时必须同步刷新）"
    echo "source_repo   : $_PROJ_DIR"
    echo "source_commit : $_SRC_COMMIT"
    echo "commit_desc   : $_SRC_DESC"
    echo "build_date    : $(date +%F)"
    echo "package_ver   : $_VERSION"
    echo
    echo "# 构建配置（各平台均为 Release，shared + static 双模式）："
    echo "#   linux-x64      build-pkg/linux-x64/{shared,static}"
    echo "#   android-arm64  build-pkg/android-arm64/{shared,static}  NDK arm64-v8a $ANDROID_PLATFORM"
    echo "#   qnx-aarch64    build-pkg/qnx-aarch64/{shared,static}   qcc gcc_ntoaarch64le（LLVM libc++，std::__1；保留 -include qnx_gpp_fix.h 兼容前缀）"
    echo
    echo "# 产物校验（sha256）："
    (cd "$_DIST_DIR" && find lib -type f | sort | xargs sha256sum)
} > "$_DIST_DIR/MANIFEST.txt"

echo "[pkg] 完成。产物结构:"
find "$_DIST_DIR" -maxdepth 2 -type d | sort
