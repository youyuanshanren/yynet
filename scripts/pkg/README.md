# yynet — C++ 网络基础库（预编译包）

yynet 是跨平台 C++ 网络原语库（Socket / TCP / UDP / 组播 / 广播 / UDS /
WebSocket / epoll-poll-select 事件循环 / 网卡信息 / Ping / SNTP）。
本工程只集成**预编译产物**，源码仓库位于 `/mnt/hdd_data/05-git/yynet`。

## 目录结构

```
3rd/yynet/
├── include/yynet/         库头文件（与库版本一致，见 MANIFEST.txt）
├── lib/
│   ├── linux-x64/         libyynet.a + libyynet.so
│   ├── android-arm64/     libyynet.a + libyynet.so
│   └── qnx-aarch64/       libyynet.a + libyynet.so
├── cmake/yynet/           find_package(yynet) 配置
└── MANIFEST.txt           产物来源 commit 与 sha256（更新产物必须刷新）
```

## 使用

```cmake
find_package(yynet REQUIRED HINTS ${CMAKE_SOURCE_DIR}/3rd/yynet/cmake/yynet
             NO_CMAKE_FIND_ROOT_PATH)
# 默认静态链接 libyynet.a；动态链接打开选项：
#   set(YYNET_USE_SHARED ON)   # find_package 之前
target_link_libraries(app PRIVATE yynet::yynet)
```

QNX 上会自动补链 `socket`；Linux 上自动补链 `Threads::Threads`；Android
（bionic）无需额外链接。

## 更新产物

在 yynet 源仓库运行 `scripts/package.sh --platform <平台>`，将 `dist/yynet/`
内容同步到本目录，MANIFEST.txt 会在打包时自动重写（commit / sha256）。
