#include "auth/AuthorizationStore.h"

#include <string.h>
#include <stddef.h>

namespace {
constexpr char kAuthKeys[2][8] = {"auth_a", "auth_b"};
constexpr char kUsageKeys[2][8] = {"usage_a", "usage_b"};
constexpr char kCommitKeys[2][9] = {"commit_a", "commit_b"};
constexpr char kTimeKeys[2][8] = {"time_a", "time_b"};

bool sameSnapshot(const AuthorizationSnapshot& left,
                  const AuthorizationSnapshot& right) {
  return left.present == right.present &&
      left.authorizationRequired == right.authorizationRequired &&
      left.contractMode == right.contractMode &&
      left.entitlement == right.entitlement &&
      left.grantVersion == right.grantVersion &&
      left.validFromUtc == right.validFromUtc &&
      left.validUntilUtc == right.validUntilUtc &&
      left.offlineSessionLimit == right.offlineSessionLimit &&
      left.offlineRuntimeLimitSec == right.offlineRuntimeLimitSec &&
      left.offlineCheckpointIntervalSec == right.offlineCheckpointIntervalSec &&
      strcmp(left.boardId, right.boardId) == 0 &&
      strcmp(left.grantId, right.grantId) == 0 &&
      strcmp(left.contractId, right.contractId) == 0 &&
      strcmp(left.quotaPeriodId, right.quotaPeriodId) == 0 &&
      strcmp(left.quotaUpdateId, right.quotaUpdateId) == 0;
}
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

bool AuthorizationStore::valid(const PairCommitRecord& record) {
  if (record.magic != kCommitMagic || record.version != kRecordVersion ||
      record.commitMarker != kCommitMarker || record.generation == 0 ||
      record.sequence == 0 || record.authSlot > 1 || record.usageSlot > 1) {
    return false;
  }
  return crc32(reinterpret_cast<const uint8_t*>(&record),
               offsetof(PairCommitRecord, crc32)) == record.crc32;
}

bool AuthorizationStore::valid(const TimeRecord& record) {
  if (record.magic != kTimeMagic || record.version != kRecordVersion ||
      record.commitMarker != kCommitMarker || record.generation == 0 ||
      !record.timeAssist.present || record.timeAssist.serverTimeUtc == 0 ||
      record.timeAssist.responseExpiresAt < record.timeAssist.serverTimeUtc ||
      record.timeAssist.grantVersion == 0 || record.timeAssist.boardId[0] == '\0' ||
      record.timeAssist.responseId[0] == '\0') {
    return false;
  }
  return crc32(reinterpret_cast<const uint8_t*>(&record), offsetof(TimeRecord, crc32)) ==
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

bool AuthorizationStore::readCommitSlot(uint8_t slot, PairCommitRecord& record) const {
  if (!opened || slot > 1) return false;
  Preferences preferences;
  if (!preferences.begin(kNamespace, true)) return false;
  const size_t length = preferences.getBytesLength(kCommitKeys[slot]);
  const bool ok = length == sizeof(PairCommitRecord) &&
      preferences.getBytes(kCommitKeys[slot], &record, sizeof(record)) == sizeof(record);
  preferences.end();
  return ok && valid(record);
}

bool AuthorizationStore::readTimeSlot(uint8_t slot, TimeRecord& record) const {
  if (!opened || slot > 1) return false;
  Preferences preferences;
  if (!preferences.begin(kNamespace, true)) return false;
  const size_t length = preferences.getBytesLength(kTimeKeys[slot]);
  const bool ok = length == sizeof(TimeRecord) &&
      preferences.getBytes(kTimeKeys[slot], &record, sizeof(record)) == sizeof(record);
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

bool AuthorizationStore::writeCommitSlot(uint8_t slot, const PairCommitRecord& record) {
  if (!opened || slot > 1) return false;
  Preferences preferences;
  if (!preferences.begin(kNamespace, false)) return false;
  const size_t written = preferences.putBytes(kCommitKeys[slot], &record, sizeof(record));
  preferences.end();
  return written == sizeof(record);
}

bool AuthorizationStore::writeTimeSlot(uint8_t slot, const TimeRecord& record) {
  if (!opened || slot > 1) return false;
  Preferences preferences;
  if (!preferences.begin(kNamespace, false)) return false;
  const size_t written = preferences.putBytes(kTimeKeys[slot], &record, sizeof(record));
  preferences.end();
  return written == sizeof(record);
}

bool AuthorizationStore::keyPresent(const char* key) const {
  if (!opened) return false;
  Preferences preferences;
  if (!preferences.begin(kNamespace, true)) return false;
  const size_t length = preferences.getBytesLength(key);
  preferences.end();
  return length > 0;
}

// The commit record is the only authority for which auth/usage pair is
// current. A write that was interrupted before its commit record leaves
// uncommitted records behind; they are ignored here and overwritten by the
// next save, so an interrupted write can never block later writes.
AuthorizationStore::Selection AuthorizationStore::select(AuthRecord authRecords[2],
                                                         UsageRecord usageRecords[2]) const {
  Selection selection{};
  if (!opened) {
    selection.status = AuthorizationStoreLoadStatus::STORAGE_UNAVAILABLE;
    return selection;
  }
  PairCommitRecord commitRecords[2]{};
  const bool authValid[2] = {readAuthSlot(0, authRecords[0]),
                             readAuthSlot(1, authRecords[1])};
  const bool usageValid[2] = {readUsageSlot(0, usageRecords[0]),
                              readUsageSlot(1, usageRecords[1])};
  const bool commitValid[2] = {readCommitSlot(0, commitRecords[0]),
                               readCommitSlot(1, commitRecords[1])};
  for (uint8_t slot = 0; slot < 2; ++slot) {
    if (authValid[slot] && authRecords[slot].generation > selection.newestGeneration) {
      selection.newestGeneration = authRecords[slot].generation;
    }
    if (usageValid[slot] && usageRecords[slot].generation > selection.newestGeneration) {
      selection.newestGeneration = usageRecords[slot].generation;
    }
    if (commitValid[slot]) {
      if (commitRecords[slot].generation > selection.newestGeneration) {
        selection.newestGeneration = commitRecords[slot].generation;
      }
      if (commitRecords[slot].sequence > selection.newestSequence) {
        selection.newestSequence = commitRecords[slot].sequence;
      }
    }
  }

  uint8_t commitOrder[2] = {0, 1};
  if (commitValid[1] &&
      (!commitValid[0] || commitRecords[1].sequence > commitRecords[0].sequence)) {
    commitOrder[0] = 1;
    commitOrder[1] = 0;
  }
  for (uint8_t order = 0; order < 2; ++order) {
    const uint8_t index = commitOrder[order];
    if (!commitValid[index]) continue;
    const PairCommitRecord& commit = commitRecords[index];
    if (!authValid[commit.authSlot] || !usageValid[commit.usageSlot] ||
        authRecords[commit.authSlot].generation != commit.generation ||
        usageRecords[commit.usageSlot].generation != commit.generation) {
      continue;
    }
    selection.hasPair = true;
    selection.authSlot = commit.authSlot;
    selection.usageSlot = commit.usageSlot;
    selection.commitSlot = index;
    selection.generation = commit.generation;
    // An older committed pair is used only when the newest commit record
    // points at a damaged slot. It is still a complete, verified pair.
    selection.status = commit.sequence == selection.newestSequence
        ? AuthorizationStoreLoadStatus::READY
        : AuthorizationStoreLoadStatus::RECOVERED_PREVIOUS_PAIR;
    return selection;
  }

  // Nothing was ever committed (for example the very first write was
  // interrupted): the store is still blank. Commit keys that exist but cannot
  // produce a pair mean real damage and stay fail-closed.
  const bool commitKeyStored = keyPresent(kCommitKeys[0]) || keyPresent(kCommitKeys[1]);
  selection.status = commitKeyStored ? AuthorizationStoreLoadStatus::GENERATION_MISMATCH
                                     : AuthorizationStoreLoadStatus::BLANK;
  return selection;
}

bool AuthorizationStore::load(AuthorizationSnapshot& snapshot, AuthorizationUsage& usage) const {
  snapshot = AuthorizationSnapshot{};
  usage = AuthorizationUsage{};
  AuthRecord authRecords[2]{};
  UsageRecord usageRecords[2]{};
  const Selection selection = select(authRecords, usageRecords);
  lastLoadStatus_ = selection.status;
  if (!selection.hasPair) return false;
  snapshot = authRecords[selection.authSlot].snapshot;
  usage = usageRecords[selection.usageSlot].usage;
  return true;
}

bool AuthorizationStore::loadTimeAssist(AuthorizationTimeAssist& timeAssist) const {
  TimeRecord records[2]{};
  const bool a = readTimeSlot(0, records[0]);
  const bool b = readTimeSlot(1, records[1]);
  if (!a && !b) {
    timeAssist = AuthorizationTimeAssist{};
    return false;
  }
  const TimeRecord& selected = !b || (a && records[0].generation >= records[1].generation)
      ? records[0] : records[1];
  timeAssist = selected.timeAssist;
  return true;
}

bool AuthorizationStore::saveSnapshot(const AuthorizationSnapshot& snapshot) {
  AuthorizationSnapshot currentSnapshot{};
  AuthorizationUsage currentUsage{};
  if (!load(currentSnapshot, currentUsage) &&
      lastLoadStatus_ != AuthorizationStoreLoadStatus::BLANK) {
    return false;
  }
  return saveSnapshotAndUsage(snapshot, currentUsage);
}

bool AuthorizationStore::saveUsage(const AuthorizationUsage& usage) {
  AuthorizationSnapshot currentSnapshot{};
  AuthorizationUsage currentUsage{};
  if (!load(currentSnapshot, currentUsage)) return false;
  return saveSnapshotAndUsage(currentSnapshot, usage);
}

bool AuthorizationStore::saveSnapshotAndUsage(const AuthorizationSnapshot& snapshot,
                                              const AuthorizationUsage& usage) {
  AuthRecord currentAuth[2]{};
  UsageRecord currentUsageRecords[2]{};
  const Selection current = select(currentAuth, currentUsageRecords);
  lastLoadStatus_ = current.status;
  if (current.status == AuthorizationStoreLoadStatus::STORAGE_UNAVAILABLE) return false;

  // Always write into the slots the current committed pair does not use, so
  // the current pair stays readable until the new commit record lands.
  // Without a current pair (blank store, or damaged records being replaced by
  // a newly verified authorization) any slot is free.
  const bool generationChanged = !current.hasPair ||
      !sameSnapshot(currentAuth[current.authSlot].snapshot, snapshot);
  if (generationChanged && current.newestGeneration == UINT32_MAX) return false;
  if (current.newestSequence == UINT32_MAX) return false;
  const uint32_t nextGeneration = generationChanged
      ? current.newestGeneration + 1 : current.generation;
  const uint32_t nextSequence = current.newestSequence + 1;
  const uint8_t authSlot = current.hasPair ? static_cast<uint8_t>(1 - current.authSlot) : 0;
  const uint8_t usageSlot = current.hasPair ? static_cast<uint8_t>(1 - current.usageSlot) : 0;
  const uint8_t commitSlot = current.hasPair ? static_cast<uint8_t>(1 - current.commitSlot) : 0;

  AuthRecord nextAuth{};
  nextAuth.generation = nextGeneration;
  nextAuth.snapshot = snapshot;
  nextAuth.crc32 = crc32(reinterpret_cast<const uint8_t*>(&nextAuth),
                         offsetof(AuthRecord, crc32));
  UsageRecord nextUsage{};
  nextUsage.generation = nextGeneration;
  nextUsage.usage = usage;
  nextUsage.crc32 = crc32(reinterpret_cast<const uint8_t*>(&nextUsage),
                          offsetof(UsageRecord, crc32));
  PairCommitRecord nextCommit{};
  nextCommit.generation = nextGeneration;
  nextCommit.sequence = nextSequence;
  nextCommit.authSlot = authSlot;
  nextCommit.usageSlot = usageSlot;
  nextCommit.crc32 = crc32(reinterpret_cast<const uint8_t*>(&nextCommit),
                           offsetof(PairCommitRecord, crc32));

  const auto failedWrite = [this]() {
    AuthorizationSnapshot fallbackSnapshot{};
    AuthorizationUsage fallbackUsage{};
    (void)load(fallbackSnapshot, fallbackUsage);
    return false;
  };

  if (!writeAuthSlot(authSlot, nextAuth)) return failedWrite();
  AuthRecord verifyAuth{};
  if (!readAuthSlot(authSlot, verifyAuth) ||
      verifyAuth.generation != nextGeneration) return failedWrite();
  if (!writeUsageSlot(usageSlot, nextUsage)) return failedWrite();
  UsageRecord verifyUsage{};
  if (!readUsageSlot(usageSlot, verifyUsage) ||
      verifyUsage.generation != nextGeneration) return failedWrite();
  if (!writeCommitSlot(commitSlot, nextCommit)) return failedWrite();
  PairCommitRecord verifyCommit{};
  if (!(readCommitSlot(commitSlot, verifyCommit) &&
      verifyCommit.generation == nextGeneration &&
      verifyCommit.sequence == nextSequence &&
      verifyCommit.authSlot == authSlot && verifyCommit.usageSlot == usageSlot)) {
    return failedWrite();
  }
  return true;
}

bool AuthorizationStore::saveTimeAssist(const AuthorizationTimeAssist& timeAssist) {
  if (!timeAssist.present || timeAssist.serverTimeUtc == 0 ||
      timeAssist.responseExpiresAt < timeAssist.serverTimeUtc ||
      timeAssist.grantVersion == 0 || timeAssist.boardId[0] == '\0' ||
      timeAssist.responseId[0] == '\0') {
    return false;
  }
  TimeRecord current[2]{};
  const bool a = readTimeSlot(0, current[0]);
  const bool b = readTimeSlot(1, current[1]);
  const uint32_t currentGeneration = a && b
      ? (current[0].generation > current[1].generation
          ? current[0].generation : current[1].generation)
      : (a ? current[0].generation : (b ? current[1].generation : 0));
  if (currentGeneration == UINT32_MAX) return false;
  const uint32_t nextGeneration = currentGeneration + 1;
  const uint8_t slot = !a ? 0 : (!b ? 1 : (current[0].generation <= current[1].generation ? 0 : 1));
  TimeRecord next{};
  next.generation = nextGeneration;
  next.timeAssist = timeAssist;
  next.crc32 = crc32(reinterpret_cast<const uint8_t*>(&next), offsetof(TimeRecord, crc32));
  if (!writeTimeSlot(slot, next)) return false;
  TimeRecord verify{};
  return readTimeSlot(slot, verify) && verify.generation == next.generation &&
      strcmp(verify.timeAssist.responseId, timeAssist.responseId) == 0;
}
