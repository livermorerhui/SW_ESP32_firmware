#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

class Preferences {
public:
  struct Value {
    std::vector<uint8_t> bytes;
  };

  inline static std::map<std::string, Value> values{};
  inline static int putCalls = 0;
  inline static int failPutAtCall = -1;
  inline static std::string failNextPutKey{};
  inline static std::string corruptReadAfterPutKey{};
  inline static std::string corruptNextReadKey{};

  static void reset() {
    values.clear();
    putCalls = 0;
    failPutAtCall = -1;
    failNextPutKey.clear();
    corruptReadAfterPutKey.clear();
    corruptNextReadKey.clear();
  }

  bool begin(const char*, bool) { return true; }
  void end() {}

  size_t putBytes(const char* key, const void* source, size_t length) {
    ++putCalls;
    if (putCalls == failPutAtCall || failNextPutKey == key) {
      failNextPutKey.clear();
      return 0;
    }
    const auto* bytes = static_cast<const uint8_t*>(source);
    values[key] = {std::vector<uint8_t>(bytes, bytes + length)};
    if (corruptReadAfterPutKey == key) {
      corruptNextReadKey = key;
      corruptReadAfterPutKey.clear();
    }
    return length;
  }

  size_t getBytesLength(const char* key) const {
    const auto it = values.find(key);
    return it == values.end() ? 0 : it->second.bytes.size();
  }

  size_t getBytes(const char* key, void* target, size_t capacity) {
    const auto it = values.find(key);
    if (it == values.end() || it->second.bytes.size() > capacity) return 0;
    std::memcpy(target, it->second.bytes.data(), it->second.bytes.size());
    if (corruptNextReadKey == key && !it->second.bytes.empty()) {
      static_cast<uint8_t*>(target)[0] ^= 0xFF;
      corruptNextReadKey.clear();
    }
    return it->second.bytes.size();
  }
};
