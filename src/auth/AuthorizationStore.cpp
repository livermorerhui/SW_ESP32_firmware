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

bool AuthorizationStore::load(AuthorizationSnapshot& snapshot, AuthorizationUsage& usage) const {
  lastLoadStatus_ = AuthorizationStoreLoadStatus::BLANK;
  snapshot = AuthorizationSnapshot{};
  usage = AuthorizationUsage{};
  if (!opened) {
    lastLoadStatus_ = AuthorizationStoreLoadStatus::STORAGE_UNAVAILABLE;
    return false;
  }

  AuthRecord authRecords[2]{};
  UsageRecord usageRecords[2]{};
  PairCommitRecord commitRecords[2]{};
  const bool authA = readAuthSlot(0, authRecords[0]);
  const bool authB = readAuthSlot(1, authRecords[1]);
  const bool usageA = readUsageSlot(0, usageRecords[0]);
  const bool usageB = readUsageSlot(1, usageRecords[1]);
  const bool commitA = readCommitSlot(0, commitRecords[0]);
  const bool commitB = readCommitSlot(1, commitRecords[1]);
  const bool anyRecord = authA || authB || usageA || usageB || commitA || commitB;
  if (!anyRecord) return false;

  int selectedAuthSlot = -1;
  int selectedUsageSlot = -1;
  uint32_t selectedGeneration = 0;
  uint32_t selectedSequence = 0;
  bool mismatch = false;

  // Once a commit record exists, an uncommitted pair must never supersede it.
  // Try the newest committed pair first, then retain an older complete pair
  // when the newest record or one of its slots was interrupted/corrupted.
  int commitOrder[2] = {0, 1};
  if (commitA && commitB && commitRecords[0].sequence < commitRecords[1].sequence) {
    commitOrder[0] = 1;
    commitOrder[1] = 0;
  }
  if (commitA || commitB) {
    for (int order = 0; order < 2; ++order) {
      const int index = commitOrder[order];
      if ((index == 0 && !commitA) || (index == 1 && !commitB)) continue;
      const PairCommitRecord& commit = commitRecords[index];
      if (commit.authSlot > 1 || commit.usageSlot > 1) {
        mismatch = true;
        continue;
      }
      const bool authValid = commit.authSlot == 0 ? authA : authB;
      const bool usageValid = commit.usageSlot == 0 ? usageA : usageB;
      const AuthRecord& auth = authRecords[commit.authSlot];
      const UsageRecord& savedUsage = usageRecords[commit.usageSlot];
      if (!authValid || !usageValid || auth.generation != commit.generation ||
          savedUsage.generation != commit.generation) {
        mismatch = true;
        continue;
      }
      selectedAuthSlot = commit.authSlot;
      selectedUsageSlot = commit.usageSlot;
      selectedGeneration = commit.generation;
      selectedSequence = commit.sequence;
      break;
    }
    if (selectedAuthSlot < 0) {
      lastLoadStatus_ = AuthorizationStoreLoadStatus::GENERATION_MISMATCH;
      return false;
    }
    const uint32_t newestSequence =
        commitA && commitB ? (commitRecords[0].sequence > commitRecords[1].sequence
                                  ? commitRecords[0].sequence : commitRecords[1].sequence)
                           : (commitA ? commitRecords[0].sequence : commitRecords[1].sequence);
    if (newestSequence != selectedSequence) mismatch = true;
  } else {
    // Pre-commit-marker records from the first implementation can still be
    // recovered only when both records agree on one generation. This path is
    // never used after a commit marker has been materialized.
    uint32_t bestGeneration = 0;
    for (uint8_t authSlot = 0; authSlot < 2; ++authSlot) {
      if (!(authSlot == 0 ? authA : authB)) continue;
      for (uint8_t usageSlot = 0; usageSlot < 2; ++usageSlot) {
        if (!(usageSlot == 0 ? usageA : usageB)) continue;
        if (authRecords[authSlot].generation == usageRecords[usageSlot].generation &&
            authRecords[authSlot].generation >= bestGeneration) {
          selectedAuthSlot = authSlot;
          selectedUsageSlot = usageSlot;
          bestGeneration = authRecords[authSlot].generation;
        }
      }
    }
    if (selectedAuthSlot < 0) {
      lastLoadStatus_ = AuthorizationStoreLoadStatus::GENERATION_MISMATCH;
      return false;
    }
    selectedGeneration = bestGeneration;
  }

  snapshot = authRecords[selectedAuthSlot].snapshot;
  usage = usageRecords[selectedUsageSlot].usage;
  if (authA && authRecords[0].generation > selectedGeneration) mismatch = true;
  if (authB && authRecords[1].generation > selectedGeneration) mismatch = true;
  if (usageA && usageRecords[0].generation > selectedGeneration) mismatch = true;
  if (usageB && usageRecords[1].generation > selectedGeneration) mismatch = true;
  lastLoadStatus_ = mismatch ? AuthorizationStoreLoadStatus::GENERATION_MISMATCH
                              : AuthorizationStoreLoadStatus::READY;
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
  if (!opened) {
    lastLoadStatus_ = AuthorizationStoreLoadStatus::STORAGE_UNAVAILABLE;
    return false;
  }
  AuthorizationSnapshot currentSnapshot{};
  AuthorizationUsage currentUsage{};
  const bool loaded = load(currentSnapshot, currentUsage);
  if (!loaded && lastLoadStatus_ != AuthorizationStoreLoadStatus::BLANK) return false;
  if (loaded && lastLoadStatus_ != AuthorizationStoreLoadStatus::READY) return false;
  (void)currentUsage;

  AuthRecord currentAuth[2]{};
  UsageRecord currentUsageRecords[2]{};
  PairCommitRecord currentCommits[2]{};
  const bool authA = readAuthSlot(0, currentAuth[0]);
  const bool authB = readAuthSlot(1, currentAuth[1]);
  const bool usageA = readUsageSlot(0, currentUsageRecords[0]);
  const bool usageB = readUsageSlot(1, currentUsageRecords[1]);
  const bool commitA = readCommitSlot(0, currentCommits[0]);
  const bool commitB = readCommitSlot(1, currentCommits[1]);

  uint32_t currentGeneration = 0;
  uint32_t currentSequence = 0;
  uint8_t currentAuthSlot = 0;
  uint8_t currentUsageSlot = 0;
  uint8_t commitSlot = 0;
  bool hasPair = false;
  if (loaded) {
    if (commitA || commitB) {
      const PairCommitRecord* selected = nullptr;
      if (commitA && commitB) {
        selected = currentCommits[0].sequence >= currentCommits[1].sequence
            ? &currentCommits[0] : &currentCommits[1];
      } else {
        selected = commitA ? &currentCommits[0] : &currentCommits[1];
      }
      const bool pairValid = (selected->authSlot == 0 ? authA : authB) &&
          (selected->usageSlot == 0 ? usageA : usageB) &&
          currentAuth[selected->authSlot].generation == selected->generation &&
          currentUsageRecords[selected->usageSlot].generation == selected->generation;
      if (!pairValid) return false;
      currentGeneration = selected->generation;
      currentSequence = selected->sequence;
      currentAuthSlot = selected->authSlot;
      currentUsageSlot = selected->usageSlot;
      commitSlot = selected == &currentCommits[0] ? 1 : 0;
      hasPair = true;
    } else {
      for (uint8_t authSlot = 0; authSlot < 2 && !hasPair; ++authSlot) {
        if (!(authSlot == 0 ? authA : authB)) continue;
        for (uint8_t usageSlot = 0; usageSlot < 2; ++usageSlot) {
          if (!(usageSlot == 0 ? usageA : usageB)) continue;
          if (currentAuth[authSlot].generation == currentUsageRecords[usageSlot].generation) {
            currentGeneration = currentAuth[authSlot].generation;
            currentAuthSlot = authSlot;
            currentUsageSlot = usageSlot;
            hasPair = true;
            break;
          }
        }
      }
    }
  }

  if (currentGeneration == UINT32_MAX) {
    return false;
  }
  const bool generationChanged = !hasPair || !sameSnapshot(currentSnapshot, snapshot);
  const uint32_t nextGeneration = generationChanged ? currentGeneration + 1 : currentGeneration;
  if (nextGeneration == 0) return false;
  const uint32_t nextSequence = currentSequence + 1;
  if (nextSequence == 0) return false;
  const uint8_t authSlot = hasPair ? static_cast<uint8_t>(1 - currentAuthSlot) : 0;
  const uint8_t usageSlot = hasPair ? static_cast<uint8_t>(1 - currentUsageSlot) : 0;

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
