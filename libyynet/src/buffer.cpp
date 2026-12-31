/************************************************************************
 * @copyright Copyright (c) 2026
 *            All rights reserved.
 * **********************************************************************
 * @brief   源码文件：buffer.cpp
 * @file    buffer.cpp
 * @author  yongliang.wang (youyuanshanren@163.com)
 * @version 0.0.1
 * @date    2026-12-07
 * **********************************************************************
 * @remarks
 ************************************************************************/

#include "yynet/buffer.h"

#include <algorithm>
#include <cstring>

namespace yynet {

Buffer::Buffer(size_t initialCapacity)
    : buf_(initialCapacity), readerIndex_(0), writerIndex_(0) {}

Buffer::~Buffer() = default;

Buffer::Buffer(Buffer &&o) noexcept
    : buf_(std::move(o.buf_)), readerIndex_(o.readerIndex_),
      writerIndex_(o.writerIndex_) {
  o.readerIndex_ = 0;
  o.writerIndex_ = 0;
}

Buffer &Buffer::operator=(Buffer &&o) noexcept {
  if (this != &o) {
    buf_ = std::move(o.buf_);
    readerIndex_ = o.readerIndex_;
    writerIndex_ = o.writerIndex_;
    o.readerIndex_ = 0;
    o.writerIndex_ = 0;
  }
  return *this;
}

size_t Buffer::readableBytes() const { return writerIndex_ - readerIndex_; }

size_t Buffer::writableBytes() const { return buf_.size() - writerIndex_; }

size_t Buffer::totalCapacity() const { return buf_.size(); }

const char *Buffer::peek() const { return buf_.data() + readerIndex_; }

char *Buffer::writable() { return buf_.data() + writerIndex_; }

void Buffer::append(const void *data, size_t len) {
  if (!data || len == 0) {
    return;
  }

  const char *src = static_cast<const char *>(data);
  std::vector<char> tmp;
  // 自追加检测（3.9）：源指针落在自身缓冲区内时，makeSpace_ 的搬移或
  // 扩容会让源指针失效，必须先把源数据拷贝到临时存储
  if (src >= buf_.data() && src < buf_.data() + buf_.size()) {
    // 源位置到写索引之间才是有效数据，超出部分没有意义，按此截断
    size_t avail = src < buf_.data() + writerIndex_
                       ? static_cast<size_t>((buf_.data() + writerIndex_) - src)
                       : 0;
    size_t copyLen = std::min(len, avail);
    tmp.assign(src, src + copyLen);
    len = copyLen;
    if (len == 0) {
      return;
    }
    src = tmp.data();
  }

  makeSpace_(len);
  std::memcpy(writable(), src, len);
  writerIndex_ += len;
}

void Buffer::append(const std::string &s) { append(s.data(), s.size()); }

void Buffer::hasWritten(size_t len) {
  writerIndex_ += len;
  if (writerIndex_ > buf_.size()) {
    writerIndex_ = buf_.size();
  }
}

void Buffer::reserve(size_t n) { makeSpace_(n); }

size_t Buffer::read(void *out, size_t maxLen) {
  size_t avail = readableBytes();
  size_t n = std::min(avail, maxLen);
  if (n > 0) {
    std::memcpy(out, peek(), n);
    readerIndex_ += n;
  }
  return n;
}

std::string Buffer::readAsString(size_t maxLen) {
  size_t n =
      (maxLen == 0) ? readableBytes() : std::min(readableBytes(), maxLen);
  std::string s(peek(), n);
  readerIndex_ += n;
  return s;
}

void Buffer::retrieve(size_t len) {
  size_t n = std::min(len, readableBytes());
  readerIndex_ += n;
  if (readerIndex_ == writerIndex_) {
    readerIndex_ = 0;
    writerIndex_ = 0;
  }
}

void Buffer::retrieveAll() {
  readerIndex_ = 0;
  writerIndex_ = 0;
}

size_t Buffer::findCRLF() const {
  size_t avail = readableBytes();
  const char *p = peek();
  for (size_t i = 0; i + 1 < avail; ++i) {
    if (p[i] == '\r' && p[i + 1] == '\n') {
      return i;
    }
  }
  return npos;
}

size_t Buffer::findNewline() const {
  size_t avail = readableBytes();
  const char *p = peek();
  for (size_t i = 0; i < avail; ++i) {
    if (p[i] == '\n') {
      return i;
    }
  }
  return npos;
}

void Buffer::swap(Buffer &other) noexcept {
  buf_.swap(other.buf_);
  std::swap(readerIndex_, other.readerIndex_);
  std::swap(writerIndex_, other.writerIndex_);
}

// ---- private ----

void Buffer::relocate_() {
  size_t n = readableBytes();
  if (n > 0) {
    std::memmove(buf_.data(), buf_.data() + readerIndex_, n);
  }
  readerIndex_ = 0;
  writerIndex_ = n;
}

void Buffer::makeSpace_(size_t needed) {
  if (writableBytes() >= needed) {
    return;
  }

  // 搬移后能不能放下
  if (readerIndex_ + writableBytes() >= needed) {
    relocate_();
    return;
  }

  // 必须扩容
  size_t newSize = std::max(buf_.size() * 2, writerIndex_ + needed);
  relocate_();
  buf_.resize(newSize);
}

} // namespace yynet
