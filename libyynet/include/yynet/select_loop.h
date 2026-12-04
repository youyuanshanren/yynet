#pragma once

// SelectLoop：EventLoopBase 的 select() 实现。
// 跨平台退化方案，Linux 上仍用 EpollLoop。接口完全相同。

#include "yynet/event_loop.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <unordered_map>

namespace yynet {

class YYNET_API SelectLoop : public EventLoopBase
{
    DELETE_COPY_MOVE( SelectLoop )

public:
    SelectLoop();
    ~SelectLoop() override;

    bool init() override { return true; }
    void run()  override;
    void stop() override;

    bool addHandler( const PollHandler& h ) override;
    bool updateHandler( Socket::FdType fd, uint32_t events ) override;
    bool removeHandler( Socket::FdType fd ) override;

    void wakeup() override;
    bool isRunning() const override { return running_.load(); }

private:
    std::mutex mtx_;
    std::unordered_map<Socket::FdType, PollHandler> handlers_;
    std::atomic<bool> running_ { false };
    std::atomic<bool> wakeup_  { false };
};

}  // namespace yynet
