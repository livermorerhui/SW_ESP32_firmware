#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

using nvs_handle_t = uint32_t;
using esp_err_t = int;
enum nvs_open_mode_t { NVS_READONLY, NVS_READWRITE };
enum {
  ESP_OK, ESP_ERR_NVS_NOT_FOUND, ESP_ERR_NVS_TYPE_MISMATCH,
  ESP_ERR_NVS_INVALID_LENGTH, ESP_FAIL
};
namespace FakeNvs {
enum class Type { U8, U32, U64, BLOB };
struct Value {
  Type type;
  std::vector<uint8_t> bytes;
  bool operator==(const Value& other) const { return type == other.type && bytes == other.bytes; }
};
using Namespace = std::map<std::string, Value>;
inline std::map<std::string, Namespace> disk;
inline std::map<nvs_handle_t, std::string> handles;
inline nvs_handle_t next = 1;
inline std::string failedRead;
inline std::string failedOpen;
inline bool failCount = false;
inline int writes = 0;
inline int failAt = -1;
inline int commits = 0;
inline int failCommitAt = -1;
inline bool fail() { return ++writes == failAt; }
inline esp_err_t set(nvs_handle_t h, const char* key, Type type, const void* data, size_t length) {
  if (!handles.count(h)) return ESP_FAIL;
  auto& ns = disk.at(handles.at(h));
  if (ns.count(key) && ns.at(key).type != type) return ESP_ERR_NVS_TYPE_MISMATCH;
  if (fail()) return ESP_FAIL;
  const auto* p = static_cast<const uint8_t*>(data);
  ns[key] = {type, {p, p + length}};
  return ESP_OK;
}
inline esp_err_t get(nvs_handle_t h, const char* key, Type type, void* data, size_t* length) {
  if (!handles.count(h) || failedRead == handles.at(h) + "/" + key) return ESP_FAIL;
  auto& ns = disk.at(handles.at(h));
  auto it = ns.find(key);
  if (it == ns.end()) return ESP_ERR_NVS_NOT_FOUND;
  if (it->second.type != type) return ESP_ERR_NVS_TYPE_MISMATCH;
  if (*length < it->second.bytes.size()) return ESP_ERR_NVS_INVALID_LENGTH;
  *length = it->second.bytes.size();
  std::memcpy(data, it->second.bytes.data(), *length);
  return ESP_OK;
}
} // namespace FakeNvs
inline esp_err_t nvs_open(const char* name, nvs_open_mode_t mode, nvs_handle_t* h) {
  if (FakeNvs::failedOpen == name) return ESP_FAIL;
  if (!FakeNvs::disk.count(name) && mode == NVS_READONLY) return ESP_ERR_NVS_NOT_FOUND;
  FakeNvs::disk.try_emplace(name);
  *h = FakeNvs::next++;
  FakeNvs::handles[*h] = name;
  return ESP_OK;
}
inline void nvs_close(nvs_handle_t h) { FakeNvs::handles.erase(h); }
inline esp_err_t nvs_commit(nvs_handle_t h) {
  // Worst case: the changed bytes survived, but commit did not acknowledge.
  return FakeNvs::handles.count(h) && ++FakeNvs::commits != FakeNvs::failCommitAt
      ? ESP_OK : ESP_FAIL;
}
inline esp_err_t nvs_get_used_entry_count(nvs_handle_t h, size_t* count) {
  if (FakeNvs::failCount || !FakeNvs::handles.count(h)) return ESP_FAIL;
  *count = FakeNvs::disk[FakeNvs::handles[h]].size();
  return ESP_OK;
}
inline esp_err_t nvs_erase_key(nvs_handle_t h, const char* key) {
  if (!FakeNvs::handles.count(h)) return ESP_FAIL;
  auto& ns = FakeNvs::disk[FakeNvs::handles[h]];
  if (!ns.count(key)) return ESP_ERR_NVS_NOT_FOUND;
  if (FakeNvs::fail()) return ESP_FAIL;
  ns.erase(key);
  return ESP_OK;
}
inline esp_err_t nvs_set_blob(nvs_handle_t h, const char* k, const void* v, size_t n) {
  return FakeNvs::set(h,k,FakeNvs::Type::BLOB,v,n);
}
inline esp_err_t nvs_get_blob(nvs_handle_t h, const char* k, void* v, size_t* n) {
  return FakeNvs::get(h,k,FakeNvs::Type::BLOB,v,n);
}
#define FAKE_NVS_INTEGER(suffix, kind, T) \
inline esp_err_t nvs_set_##suffix(nvs_handle_t h, const char* k, T v) { \
  return FakeNvs::set(h,k,FakeNvs::Type::kind,&v,sizeof(v)); \
} \
inline esp_err_t nvs_get_##suffix(nvs_handle_t h, const char* k, T* v) { \
  size_t n = sizeof(T); return FakeNvs::get(h,k,FakeNvs::Type::kind,v,&n); \
}
FAKE_NVS_INTEGER(u8, U8, uint8_t)
FAKE_NVS_INTEGER(u32, U32, uint32_t)
FAKE_NVS_INTEGER(u64, U64, uint64_t)
#undef FAKE_NVS_INTEGER
