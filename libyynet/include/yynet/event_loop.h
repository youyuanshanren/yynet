/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   事件类型（与 epoll EPOLLIN/EPOLLOUT 等对齐，跨平台）
 * @file    event_loop.h
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "yynet/export.h"
#include "yynet/global_macro.h"
#include "yynet/socket.h"

#if defined( _WIN32 )
#include <winsock2.h>
#else
#include <sys/socket.h>
#endif

namespace yynet {

/************************************************************************
 * @brief   事件类型（与 epoll EPOLLIN/EPOLLOUT 等对齐，跨平台）
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/
struct PollEvent
{
    static constexpr uint32_t kNone   = 0;
    static constexpr uint32_t kRead   = 1 << 0;  // 可读
    static constexpr uint32_t kWrite  = 1 << 1;  // 可写
    static constexpr uint32_t kClosed = 1 << 2;  // 对端关闭 / 读半关闭
    static constexpr uint32_t kError  = 1 << 3;  // 错误
};

/************************************************************************
 * @brief   Poll 条目：fd + 事件掩码 + 回调
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/
struct PollHandler
{
    Socket::FdType fd { Socket::kInvalidFd };
    uint32_t events { PollEvent::kRead };
    std::function<void()> onRead;
    std::function<void()> onWrite;
    std::function<void()> onClose;
    std::function<void()> onError;
};

/************************************************************************
 * @brief   事件循环基类（接口）。
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *          实现有：EpollLoop（Linux 主力）/ PollLoop / SelectLoop。
 *          run() 阻塞直到 stop()。所有 add/update/remove 操作线程安全，
 *          可从任意线程跨线程操作（内部走 eventfd / pipe 唤醒）。
 *          使用：持有基类指针即可，业务代码不依赖具体实现。
 ************************************************************************/
class YYNET_API EventLoopBase
{
public:
    virtual ~EventLoopBase() = default;

    virtual bool init() = 0;
    virtual void run()  = 0;  // 阻塞
    virtual void stop() = 0;

    virtual bool addHandler( const PollHandler& h )                  = 0;
    virtual bool updateHandler( Socket::FdType fd, uint32_t events ) = 0;
    virtual bool removeHandler( Socket::FdType fd )                  = 0;

    // 唤醒 run() 中的线程（跨线程 add/update/remove 后内部也会调用）
    virtual void wakeup() = 0;

    virtual bool isRunning() const = 0;
};

}  // namespace yynet
