/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   TCP 服务器：bind + listen，accept 新连接并生成 TcpConnection。
 * @file    tcp_server.h
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#pragma once

#include <functional>
#include <memory>
#include <mutex>
#include <unordered_set>

#include "yynet/event_loop.h"
#include "yynet/export.h"
#include "yynet/global_macro.h"
#include "yynet/socket.h"
#include "yynet/socket_address.h"
#include "yynet/tcp_connection.h"

namespace yynet {

/************************************************************************
 * @brief   TCP 服务器：bind + listen，accept 新连接并生成 TcpConnection。
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *          accept 本身是一个非阻塞 poll 事件，在 EventLoop 上监听。
 *          新连接默认开启 non-blocking、TCP_NODELAY。
 ************************************************************************/
class YYNET_API TcpServer {
  DELETE_COPY_MOVE(TcpServer)

public:
  using ConnectionCallback = std::function<void(TcpConnection::Ptr)>;

  /************************************************************************
   * @brief   以指定事件循环构造 TCP 服务器
   * @param   loop 用于监听 accept 事件的事件循环
   * **********************************************************************
   * @remarks
   ************************************************************************/
  TcpServer(EventLoopBase *loop);

  /************************************************************************
   * @brief   析构服务器并停止监听、关闭所有已接受的连接
   * **********************************************************************
   * @remarks
   * 析构时调用 stop
   ************************************************************************/
  ~TcpServer();

  /************************************************************************
   * @brief   在指定本地地址上创建监听 socket 并开始接收连接
   * @param   addr 本地监听地址
   * @return  true 表示 socket 创建、bind、listen 及事件注册成功；false
   *           表示创建或绑定监听失败
   * **********************************************************************
   * @remarks
   * 监听 socket 设为非阻塞并开启 SO_REUSEADDR 和 SO_REUSEPORT
   * 新连接由 handleAccept 接受并生成 TcpConnection
   ************************************************************************/
  bool listen(const SocketAddress &addr);

  /************************************************************************
   * @brief   在指定 IP 地址和端口上开始监听
   * @param   ip 本地 IP 地址
   * @param   port 本地端口
   * @return  true 表示监听成功；false 表示创建或绑定监听失败
   * **********************************************************************
   * @remarks
   * 内部构造 SocketAddress 后调用地址版本的 listen
   ************************************************************************/
  bool listen(const std::string &ip, int port);

  /************************************************************************
   * @brief   停止监听并关闭所有已接受的连接
   * **********************************************************************
   * @remarks
   * 注销监听 fd 并从集合中取出连接后在锁外逐个关闭
   ************************************************************************/
  void stop();

  /************************************************************************
   * @brief   设置新连接建立时触发的回调
   * @param   cb 新连接回调，参数为 TcpConnection::Ptr
   * **********************************************************************
   * @remarks
   ************************************************************************/
  void setConnectionCallback(ConnectionCallback cb) {
    connectionCb_ = std::move(cb);
  }

  /************************************************************************
   * @brief   获取当前服务器管理的连接数量
   * @return  返回当前活跃连接数
   * **********************************************************************
   * @remarks
   ************************************************************************/
  size_t connectionCount() const;

  /************************************************************************
   * @brief   获取服务器的本地监听地址
   * @return  返回本地 SocketAddress 的常量引用
   * **********************************************************************
   * @remarks
   ************************************************************************/
  const SocketAddress &localAddress() const { return local_; }

private:
  /************************************************************************
   * @brief   处理监听 socket 的可读事件，循环 accept 新连接并创建
   * TcpConnection
   * **********************************************************************
   * @remarks
   *          一直 accept 到 EAGAIN 为止；非 EAGAIN 错误（含 EMFILE、
   *          回调里 stop() 后 fd 已关的 EBADF）退出循环，避免忙等死循环。
   *          新连接加入集合、注册关闭时自动移除的回调，start 后再触发
   *          连接回调。对象在本轮回调中被销毁时通过 alive 存活标记退出。
   ************************************************************************/
  void handleAccept(const std::weak_ptr<int> &alive);

  /************************************************************************
   * @brief   处理监听 socket 的可读事件入口，先检查对象是否存活
   * **********************************************************************
   * @remarks
   ************************************************************************/
  void handleAcceptEntry(const std::weak_ptr<int> &alive);

  EventLoopBase *loop_;
  Socket listenFd_;
  SocketAddress local_;
  bool listening_{false};

  // 存活标记：removeHandler 异步生效前，事件循环仍可能派发本对象的
  // 回调；回调入口检查 weak_ptr 过期与否，避免访问已析构对象（UAF，3.8）。
  std::shared_ptr<int> alive_{std::make_shared<int>(0)};

  ConnectionCallback connectionCb_;

  mutable std::mutex mtx_;
  std::unordered_set<TcpConnection::Ptr> connections_;

  std::shared_ptr<TcpConnection> makeConnection_(Socket::FdType fd,
                                                 const SocketAddress &peer);
};

} // namespace yynet
