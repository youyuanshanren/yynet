#pragma once

#include <memory>

#define DELETE_COPY(Class)                                                      \
    Class(const Class&) = delete;                                               \
    Class& operator=(const Class&) = delete;

#define DELETE_MOVE(Class)                                                       \
    Class(Class&&) = delete;                                                    \
    Class& operator=(Class&&) = delete;

#define DELETE_COPY_MOVE(Class)                                                 \
    DELETE_COPY(Class) DELETE_MOVE(Class)

// 经典 Pimpl：类内只有一个 unique_ptr<Impl>，构造/析构/移动在 .cpp 里定义。
// 与 yytools 的 DATA_STRUCT 语义相同。
#define DATA_STRUCT(Class)        class Impl; std::unique_ptr<Impl> impl_;
#define DATA_STRUCT_UNIQUE(Class) DATA_STRUCT(Class)

namespace yynet {

// 不可复制不可移动基类（可选继承）
class noncopyable {
protected:
    noncopyable()  = default;
    ~noncopyable() = default;
    noncopyable(const noncopyable&) = delete;
    noncopyable& operator=(const noncopyable&) = delete;
};

}  // namespace yynet
