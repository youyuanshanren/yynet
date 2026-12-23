/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   经典 Pimpl：类内只有一个 unique_ptr<Impl>，构造/析构/移动在 .cpp
 * 里定义。
 * @file    global_macro.h
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#pragma once

#include <memory>

#define DELETE_COPY(Class)                                                     \
  Class(const Class &) = delete;                                               \
  Class &operator=(const Class &) = delete;

#define DELETE_MOVE(Class)                                                     \
  Class(Class &&) = delete;                                                    \
  Class &operator=(Class &&) = delete;

#define DELETE_COPY_MOVE(Class) DELETE_COPY(Class) DELETE_MOVE(Class)

// 经典 Pimpl：类内只有一个 unique_ptr<Impl>，构造/析构/移动在 .cpp 里定义。
// 与 yytools 的 DATA_STRUCT 语义相同。
#define DATA_STRUCT(Class)                                                     \
  class Impl;                                                                  \
  std::unique_ptr<Impl> impl_;
#define DATA_STRUCT_UNIQUE(Class) DATA_STRUCT(Class)

namespace yynet {

// 不可复制不可移动基类（可选继承）
class noncopyable {
protected:
  /************************************************************************
   * @brief   默认构造不可复制基类
   * **********************************************************************
   * @remarks
   * 作为可选基类继承，禁止派生类被复制和移动。
   ************************************************************************/
  noncopyable() = default;

  /************************************************************************
   * @brief   默认析构不可复制基类
   * **********************************************************************
   * @remarks
   ************************************************************************/
  ~noncopyable() = default;

  /************************************************************************
   * @brief   禁止复制构造
   * **********************************************************************
   * @remarks
   * 作为可选基类，用于禁止派生类被复制。
   ************************************************************************/
  noncopyable(const noncopyable &) = delete;
  noncopyable &operator=(const noncopyable &) = delete;
};

} // namespace yynet
