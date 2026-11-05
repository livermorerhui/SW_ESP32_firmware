#pragma once

#include <Preferences.h>

#include "auth/AuthorizationTypes.h"

class AuthorizationStore final {
public:
  bool begin();
  bool load(AuthorizationSnapshot& snapshot, AuthorizationUsage& usage) const;
  bool loadTimeAssist(AuthorizationTimeAssist& timeAssist) const;
  bool saveSnapshot(const AuthorizationSnapshot& snapshot);
  bool saveUsage(const AuthorizationUsage& usage);
  bool saveTimeAssist(const AuthorizationTimeAssist& timeAssist);

private:
  static constexpr const char* kNamespace = "sw_auth";
  static constexpr uint32_t kAuthMagic = 0x53574155; // SWAU
  static constexpr uint32_t kUsageMagic = 0x53575553; // SWUS
  static constexpr uint32_t kTimeMagic = 0x53575441; // SWTA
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

  struct TimeRecord {
    uint32_t magic = kTimeMagic;
    uint16_t version = kRecordVersion;
    uint16_t reserved = 0;
    uint32_t generation = 0;
    uint32_t commitMarker = kCommitMarker;
    AuthorizationTimeAssist timeAssist{};
    uint32_t crc32 = 0;
  };

  static uint32_t crc32(const uint8_t* data, size_t length);
  static bool valid(const AuthRecord& record);
  static bool valid(const UsageRecord& record);
  static bool valid(const TimeRecord& record);
  bool readAuthSlot(uint8_t slot, AuthRecord& record) const;
  bool readUsageSlot(uint8_t slot, UsageRecord& record) const;
  bool readTimeSlot(uint8_t slot, TimeRecord& record) const;
  bool writeAuthSlot(uint8_t slot, const AuthRecord& record);
  bool writeUsageSlot(uint8_t slot, const UsageRecord& record);
  bool writeTimeSlot(uint8_t slot, const TimeRecord& record);
  bool opened = false;
};
