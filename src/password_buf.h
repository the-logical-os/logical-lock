// Secure UTF-8 password buffer with strict cap and guaranteed explicit_bzero wipe.
#pragma once
#include <cstddef>
#include <cstring>
#include <strings.h>

namespace llock {

class PasswordBuffer {
public:
  static constexpr size_t kMaxBytes = 255;

  PasswordBuffer() = default;
  ~PasswordBuffer() { wipe(); }
  PasswordBuffer(const PasswordBuffer &) = delete;
  PasswordBuffer &operator=(const PasswordBuffer &) = delete;

  bool appendUtf8(const char *s, size_t n) {
    if (!s || n == 0 || n > kMaxBytes || len_ + n > kMaxBytes)
      return false;
    for (size_t i = 0; i < n; ++i)
      if (s[i] == '\0')
        return false;
    std::memcpy(buf_ + len_, s, n);
    len_ += n;
    buf_[len_] = '\0';
    return true;
  }

  bool popUtf8() {
    if (len_ == 0)
      return false;
    do {
      --len_;
    } while (len_ > 0 && (static_cast<unsigned char>(buf_[len_]) & 0xC0u) == 0x80u);
    explicit_bzero(buf_ + len_, sizeof(buf_) - len_);
    return true;
  }

  void wipe() {
    explicit_bzero(buf_, sizeof(buf_));
    len_ = 0;
  }

  bool empty() const { return len_ == 0; }
  size_t size() const { return len_; }
  const char *data() const { return buf_; }

  size_t charCount() const {
    size_t count = 0;
    for (size_t i = 0; i < len_; ++i) {
      if ((static_cast<unsigned char>(buf_[i]) & 0xC0u) != 0x80u)
        ++count;
    }
    return count;
  }

private:
  char buf_[kMaxBytes + 1] = {};
  size_t len_ = 0;
};

} // namespace llock
