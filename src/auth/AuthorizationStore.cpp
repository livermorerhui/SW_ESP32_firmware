#include "auth/AuthorizationStore.h"

#include <stddef.h>

namespace {
constexpr char kAuthKeys[2][8] = {"auth_a", "auth_b"};
constexpr char kUsageKeys[2][8] = {"usage_a", "usage_b"};
}

uint32_t AuthorizationStore::crc32(const uint8_t* data, size_t length) {
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < length; ++i) {
    crc ^= data[i];
    for (uint8_t bit = 0; bit < 8; ++bit) {
      crc = (crc >> 1) ^ (0xEDB88320u & (-(static_cast<int32_t>(crc & 1u))));
    }
  }
  return ~crc;
}

bool AuthorizationStore::valid(const AuthRecord& record) {
  if (record.magic != kAuthMagic || record.version != kRecordVersion ||
      record.commitMarker != kCommitMarker || record.generation == 0) {
    return false;
  }
  return crc32(reinterpret_cast<const uint8_t*>(&record), offsetof(AuthRecord, crc32)) ==
      record.crc32;
}

bool AuthorizationStore::valid(const UsageRecord& record) {
  if (record.magic != kUsageMagic || record.version != kRecordVersion ||
      record.commitMarker != kCommitMarker || record.generation == 0) {
    return false;
  }
  return crc32(reinterpret_cast<const uint8_t*>(&record), offsetof(UsageRecord, crc32)) ==
      record.crc32;
}

bool AuthorizationStore::begin() {
  if (opened) return true;
  Preferences probe;
  opened = probe.begin(kNamespace, false);
  probe.end();
  return opened;
}

bool AuthorizationStore::readAuthSlot(uint8_t slot, AuthRecord& record) const {
  if (!opened || slot > 1) return false;
  Preferences preferences;
  if (!preferences.begin(kNamespace, true)) return false;
  const size_t length = preferences.getBytesLength(kAuthKeys[slot]);
  const bool ok = length == sizeof(AuthRecord) &&
      preferences.getBytes(kAuthKeys[slot], &record, sizeof(record)) == sizeof(record);
  preferences.end();
  return ok && valid(record);
}

bool AuthorizationStore::readUsageSlot(uint8_t slot, UsageRecord& record) const {
  if (!opened || slot > 1) return false;
  Preferences preferences;
  if (!preferences.begin(kNamespace, true)) return false;
  const size_t length = preferences.getBytesLength(kUsageKeys[slot]);
  const bool ok = length == sizeof(UsageRecord) &&
      preferences.getBytes(kUsageKeys[slot], &record, sizeof(record)) == sizeof(record);
  preferences.end();
  return ok && valid(record);
}

bool AuthorizationStore::writeAuthSlot(uint8_t slot, const AuthRecord& record) {
  if (!opened || slot > 1) return false;
  Preferences preferences;
  if (!preferences.begin(kNamespace, false)) return false;
  const size_t written = preferences.putBytes(kAuthKeys[slot], &record, sizeof(record));
  preferences.end();
  return written == sizeof(record);
}

bool AuthorizationStore::writeUsageSlot(uint8_t slot, const UsageRecord& record) {
  if (!opened || slot > 1) return false;
  Preferences preferences;
  if (!preferences.begin(kNamespace, false)) return false;
  const size_t written = preferences.putBytes(kUsageKeys[slot], &record, sizeof(record));
  preferences.end();
  return written == sizeof(record);
}

bool AuthorizationStore::load(AuthorizationSnapshot& snapshot, AuthorizationUsage& usage) const {
  AuthRecord authRecords[2]{};
  UsageRecord usageRecords[2]{};
  const bool authA = readAuthSlot(0, authRecords[0]);
  const bool authB = readAuthSlot(1, authRecords[1]);
  const bool usageA = readUsageSlot(0, usageRecords[0]);
  const bool usageB = readUsageSlot(1, usageRecords[1]);

  if (authA || authB) {
    const AuthRecord& selected = !authB || (authA && authRecords[0].generation >= authRecords[1].generation)
        ? authRecords[0] : authRecords[1];
    snapshot = selected.snapshot;
  } else {
    snapshot = AuthorizationSnapshot{};
  }
  if (usageA || usageB) {
    const UsageRecord& selected = !usageB || (usageA && usageRecords[0].generation >= usageRecords[1].generation)
        ? usageRecords[0] : usageRecords[1];
    usage = selected.usage;
  } else {
    usage = AuthorizationUsage{};
  }
  return authA || authB || usageA || usageB;
}

bool AuthorizationStore::saveSnapshot(const AuthorizationSnapshot& snapshot) {
  AuthRecord current[2]{};
  const bool a = readAuthSlot(0, current[0]);
  const bool b = readAuthSlot(1, current[1]);
  const uint32_t currentGeneration = a && b
      ? max(current[0].generation, current[1].generation)
      : (a ? current[0].generation : (b ? current[1].generation : 0));
  const uint32_t nextGeneration = currentGeneration + 1;
  const uint8_t slot = !a ? 0 : (!b ? 1 : (current[0].generation <= current[1].generation ? 0 : 1));
  AuthRecord next{};
  next.generation = nextGeneration;
  next.snapshot = snapshot;
  next.crc32 = crc32(reinterpret_cast<const uint8_t*>(&next), offsetof(AuthRecord, crc32));
  if (!writeAuthSlot(slot, next)) return false;
  AuthRecord verify{};
  return readAuthSlot(slot, verify) && verify.generation == next.generation;
}

bool AuthorizationStore::saveUsage(const AuthorizationUsage& usage) {
  UsageRecord current[2]{};
  const bool a = readUsageSlot(0, current[0]);
  const bool b = readUsageSlot(1, current[1]);
  const uint32_t currentGeneration = a && b
      ? max(current[0].generation, current[1].generation)
      : (a ? current[0].generation : (b ? current[1].generation : 0));
  const uint32_t nextGeneration = currentGeneration + 1;
  const uint8_t slot = !a ? 0 : (!b ? 1 : (current[0].generation <= current[1].generation ? 0 : 1));
  UsageRecord next{};
  next.generation = nextGeneration;
  next.usage = usage;
  next.crc32 = crc32(reinterpret_cast<const uint8_t*>(&next), offsetof(UsageRecord, crc32));
  if (!writeUsageSlot(slot, next)) return false;
  UsageRecord verify{};
  return readUsageSlot(slot, verify) && verify.generation == next.generation;
}
