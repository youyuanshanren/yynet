/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   yynet 统一日志实现
 * @file    log.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-23
 * **********************************************************************
 * @remarks
 * - 默认输出格式（与 debug_simple.h 对齐）：
 *   [2026-12-23 21:02:35:947][yynet][F][1012389][main.cpp:5][func]:msg
 * - 有 LogSink 时关闭 stderr 输出，全部交给外部回调归一化。
 ************************************************************************/

#include "yynet/log.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <mutex>

#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#endif

#if !defined(_WIN32) && !defined(__ANDROID__) && !defined(__QNX__) &&          \
    !defined(__QNXNTO__)
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace yynet {
namespace {

// ---- 全局状态 ----
// 7.14：级别为原子变量，跨线程 setLogLevel 与写日志无数据竞争
std::atomic<LogLevel> g_currentLevel(LogLevel::Info);
LogSink g_sink;
std::mutex g_stateMutex; // 保护 g_sink 的读写

// ------------------------------------------------------------------
// 7.14：防重入守卫——sink 内再次打日志时直接走 stderr，避免无限递归
// ------------------------------------------------------------------
struct SinkReentryGuard {
  bool &flag;
  explicit SinkReentryGuard(bool &f) : flag(f) { flag = true; }
  ~SinkReentryGuard() { flag = false; }
};

// ------------------------------------------------------------------
// pthread_t 转 int64_t：兼容整型（Android/QNX）和指针型（Linux glibc）
// （仅非 Windows 平台使用：MinGW/MSVC 下不提供 pthread_t）
// ------------------------------------------------------------------
#if !defined(_WIN32)
inline int64_t pthreadIdToInt(pthread_t t) { return static_cast<int64_t>(t); }

inline int64_t pthreadIdToInt(void *p) {
  return static_cast<int64_t>(reinterpret_cast<uintptr_t>(p));
}
#endif

// ------------------------------------------------------------------
// 跨平台线程 ID（仅用于日志标识）
// ------------------------------------------------------------------
int64_t currentThreadId() {
#ifdef _WIN32
  return static_cast<int64_t>(::GetCurrentThreadId());
#elif defined(__QNX__) || defined(__QNXNTO__) || defined(__ANDROID__)
  return pthreadIdToInt(pthread_self());
#else
  return static_cast<int64_t>(syscall(SYS_gettid));
#endif
}

// ------------------------------------------------------------------
// 获取当前时间戳（含毫秒），格式：2026-12-23 21:02:35:947
// ------------------------------------------------------------------
const char *getTimestamp() {
  static thread_local char buf[32]{0};

  auto now = std::chrono::system_clock::now();
  std::time_t now_time_t = std::chrono::system_clock::to_time_t(now);
  std::tm *now_tm = std::localtime(&now_time_t);

  strftime(buf, sizeof(buf), "%F %T", now_tm);

  auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                now.time_since_epoch()) %
            1000;

  // 追加毫秒
  int len = static_cast<int>(strlen(buf));
  snprintf(buf + len, sizeof(buf) - len, ":%03ld",
           static_cast<long>(ms.count()));
  return buf;
}

// ------------------------------------------------------------------
// 7.14：默认 stderr 输出
// ------------------------------------------------------------------
void logToStderr(LogLevel level, const char *file, int line, const char *func,
                 const char *msg) {
  fprintf(stderr, "[%s][yynet][%s][%ld][%s:%d][%s]:%s\n", getTimestamp(),
          logLevelChar(level), currentThreadId(), file ? file : "?", line,
          func ? func : "?", msg);
}

} // namespace

// ======================================================================
// 公开 API
// ======================================================================

void setLogLevel(LogLevel level) {
  g_currentLevel.store(level, std::memory_order_relaxed);
}

LogLevel logLevel() { return g_currentLevel.load(std::memory_order_relaxed); }

void setLogSink(LogSink sink) {
  std::lock_guard<std::mutex> lock(g_stateMutex);
  g_sink = std::move(sink);
}

const char *logLevelChar(LogLevel level) {
  switch (level) {
  case LogLevel::Fatal:
    return "F";
  case LogLevel::Critical:
    return "C";
  case LogLevel::Error:
    return "E";
  case LogLevel::Warning:
    return "W";
  case LogLevel::Notice:
    return "N";
  case LogLevel::Info:
    return "I";
  case LogLevel::Debug:
    return "D";
  case LogLevel::Trace:
    return "T";
  default:
    return "?";
  }
}

void logDispatch(LogLevel level, const char *file, int line, const char *func,
                 const char *fmt, ...) {
  // ① 级别过滤（原子读）
  if (level > g_currentLevel.load(std::memory_order_relaxed)) {
    return;
  }

  // ② vsnprintf 拼装消息体
  char msg[1024];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(msg, sizeof(msg), fmt, ap);
  va_end(ap);

  // ③ 分派：先在锁内取 sink 副本，解锁后再调用（7.14）
  //    持锁调用用户回调会在 sink 内再次打日志 / setLogSink 时自死锁。
  LogSink sink;
  {
    std::lock_guard<std::mutex> lock(g_stateMutex);
    sink = g_sink;
  }
  if (sink) {
    // 防重入：sink 内再次打日志直接走 stderr，避免无限递归
    static thread_local bool t_inSink = false;
    if (t_inSink) {
      logToStderr(level, file, line, func, msg);
      return;
    }
    SinkReentryGuard guard(t_inSink);
    sink(level, file, line, func, std::string(msg));
  } else {
    // 默认输出：[时间][标签][级别][TID][文件:行][函数]:消息
    logToStderr(level, file, line, func, msg);
  }
}

} // namespace yynet
