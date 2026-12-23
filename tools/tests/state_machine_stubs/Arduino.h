#pragma once

// Minimal Arduino surface for compiling SystemStateMachine on the host.
// Time is fully controlled by the test through g_fakeNowMs.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

using std::uint8_t;
using std::uint16_t;
using std::uint32_t;

// macOS/BSD and glibc 2.38+ declare strlcpy themselves; redefining it inline
// there is a compile error with gcc (seen on the GitHub ubuntu runner).
#if !defined(__APPLE__) && !defined(__FreeBSD__) && \
    !(defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 38)))
inline size_t strlcpy(char* dst, const char* src, size_t size) {
  const size_t len = std::strlen(src);
  if (size) {
    const size_t n = len >= size ? size - 1 : len;
    std::memcpy(dst, src, n);
    dst[n] = '\0';
  }
  return len;
}
#endif

extern uint32_t g_fakeNowMs;
inline uint32_t millis() { return g_fakeNowMs; }

class String {
 public:
  String() = default;
  String(const char* value) : value_(value ? value : "") {}
  const char* c_str() const { return value_.c_str(); }
  size_t length() const { return value_.length(); }
  bool operator==(const char* other) const { return value_ == (other ? other : ""); }
  bool equalsIgnoreCase(const char* other) const {
    const std::string rhs(other ? other : "");
    if (value_.size() != rhs.size()) return false;
    for (size_t i = 0; i < rhs.size(); ++i) {
      char a = value_[i];
      char b = rhs[i];
      if (a >= 'a' && a <= 'z') a -= 'a' - 'A';
      if (b >= 'a' && b <= 'z') b -= 'a' - 'A';
      if (a != b) return false;
    }
    return true;
  }

 private:
  std::string value_;
};
