/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   可变长读写缓冲区（环形头指针版本）
 * @file    buffer.h
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "yynet/export.h"

namespace yynet {

/************************************************************************
 * @brief   可变长读写缓冲区（环形头指针版本）
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 *          写入从尾部追加，读取从头弹出，空间不够时自动扩容。
 *          不做多线程同步（调用方自己串行化）。
 ************************************************************************/
class YYNET_API Buffer
{
public:
    explicit Buffer( size_t initialCapacity = 1024 );
    ~Buffer();

    // 不可拷贝，可移动
    Buffer( const Buffer& )            = delete;
    Buffer& operator=( const Buffer& ) = delete;
    Buffer( Buffer&& ) noexcept;
    Buffer& operator=( Buffer&& ) noexcept;

    size_t readableBytes() const;
    size_t writableBytes() const;
    size_t totalCapacity() const;

    const char* peek() const;
    char* writable();

    // 写：尾部追加
    void append( const void* data, size_t len );
    void append( const std::string& s );

    // 通知已写入 len 字节（reserve + writable 后手动调）
    void hasWritten( size_t len );

    // 预留 n 字节写空间（必要时扩容 / 搬移 / 重分配）
    void reserve( size_t n );

    // 读：从头弹出，返回实际读取字节数
    size_t read( void* out, size_t maxLen );
    std::string readAsString( size_t maxLen = 0 );

    // 不读取，仅把头部 readerIndex 往前推
    void retrieve( size_t len );
    void retrieveAll();

    // 查找
    // 找 \r\n 或 \n，返回位置；找不到返回 npos
    static constexpr size_t npos = static_cast<size_t>( -1 );
    size_t findCRLF() const;
    size_t findNewline() const;

    // 交换
    void swap( Buffer& other ) noexcept;

private:
    void makeSpace_( size_t needed );
    void relocate_();

    std::vector<char> buf_;
    size_t readerIndex_;
    size_t writerIndex_;
};

}  // namespace yynet
