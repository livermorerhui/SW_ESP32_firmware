#pragma once

#include <Preferences.h>

#include "auth/AuthorizationTypes.h"

enum class AuthorizationStoreLoadStatus : uint8_t {
  BLANK = 0,
  READY,
  STORAGE_UNAVAILABLE,
  // Records exist but no committed pair can be read. Start stays blocked
  // until a newly verified authorization is saved.
  GENERATION_MISMATCH,
  // The newest committed pair was damaged and the previous committed pair is
  // in use. Loading succeeded; the next save replaces the damaged slots.
  RECOVERED_PREVIOUS_PAIR,
};

class AuthorizationStore final {
public:
  bool begin();
  bool load(AuthorizationSnapshot& snapshot, AuthorizationUsage& usage) const;
  AuthorizationStoreLoadStatus loadStatus() const { return lastLoadStatus_; }
  bool loadTimeAssist(AuthorizationTimeAssist& timeAssist) const;
  bool saveSnapshotAndUsage(const AuthorizationSnapshot& snapshot,
                            const AuthorizationUsage& usage);
  bool saveSnapshot(const AuthorizationSnapshot& snapshot);
  bool saveUsage(const AuthorizationUsage& usage);
  bool saveTimeAssist(const AuthorizationTimeAssist& timeAssist);

private:
  static constexpr const char* kNamespace = "sw_auth";
  static constexpr uint32_t kAuthMagic = 0x53574155; // SWAU
  static constexpr uint32_t kUsageMagic = 0x53575553; // SWUS
  static constexpr uint32_t kTimeMagic = 0x53575441; // SWTA
  static constexpr uint32_t kCommitMagic = 0x5357434D; // SWCM
  static constexpr uint16_t kRecordVersion = 2;
  static constexpr uint32_t kCommitMarker = 0xA17C0DED;

  struct AuthRecord {
    uint32_t magic = kAuthMagic;
    uint16_t version = kRecordVersion;
    uint16_t reserved = 0;
    uint32_t generation = 0;
    uint32_t commitMarker = kCommitMarker;
    AuthorizationSnapshot snapshot{};
    uint32_t crc32 = 0;
  };

  struct UsageRecord {
    uint32_t magic = kUsageMagic;
    uint16_t version = kRecordVersion;
    uint16_t reserved = 0;
    uint32_t generation = 0;
    uint32_t commitMarker = kCommitMarker;
    AuthorizationUsage usage{};
    uint32_t crc32 = 0;
  };

  // A commit record is written only after both target slots have been read
  // back successfully. Its slot pointers make the two-key update visible as
  // one pair on the next boot; the sequence also covers usage-only updates
  // that keep the same authorization generation.
  struct PairCommitRecord {
    uint32_t magic = kCommitMagic;
    uint16_t version = kRecordVersion;
    uint16_t reserved = 0;
    uint32_t generation = 0;
    uint32_t sequence = 0;
    uint8_t authSlot = 0;
    uint8_t usageSlot = 0;
    uint16_t reserved2 = 0;
    uint32_t commitMarker = kCommitMarker;
    uint32_t crc32 = 0;
  };

  struct TimeRecord {
    uint32_t magic = kTimeMagic;
    uint16_t version = kRecordVersion;
    uint16_t reserved = 0;
    uint32_t generation = 0;
    uint32_t commitMarker = kCommitMarker;
    AuthorizationTimeAssist timeAssist{};
    uint32_t crc32 = 0;
  };

  struct Selection {
    AuthorizationStoreLoadStatus status = AuthorizationStoreLoadStatus::BLANK;
    bool hasPair = false;
    uint8_t authSlot = 0;
    uint8_t usageSlot = 0;
    uint8_t commitSlot = 0;
    uint32_t generation = 0;
    // Highest values found in any readable record, committed or not. New
    // writes go above them so leftovers can never be mistaken for a pair.
    uint32_t newestGeneration = 0;
    uint32_t newestSequence = 0;
  };

  static uint32_t crc32(const uint8_t* data, size_t length);
  Selection select(AuthRecord authRecords[2], UsageRecord usageRecords[2]) const;
  bool keyPresent(const char* key) const;
  static bool valid(const AuthRecord& record);
  static bool valid(const UsageRecord& record);
  static bool valid(const PairCommitRecord& record);
  static bool valid(const TimeRecord& record);
  bool readAuthSlot(uint8_t slot, AuthRecord& record) const;
  bool readUsageSlot(uint8_t slot, UsageRecord& record) const;
  bool readCommitSlot(uint8_t slot, PairCommitRecord& record) const;
  bool readTimeSlot(uint8_t slot, TimeRecord& record) const;
  bool writeAuthSlot(uint8_t slot, const AuthRecord& record);
  bool writeUsageSlot(uint8_t slot, const UsageRecord& record);
  bool writeCommitSlot(uint8_t slot, const PairCommitRecord& record);
  bool writeTimeSlot(uint8_t slot, const TimeRecord& record);
  bool opened = false;
  mutable AuthorizationStoreLoadStatus lastLoadStatus_ =
      AuthorizationStoreLoadStatus::BLANK;
};
