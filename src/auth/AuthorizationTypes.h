#pragma once

#include <Arduino.h>
#include <stdint.h>

enum class AuthorizationContractMode : uint8_t {
  FULL_PAID = 1,
  INSTALLMENT = 2,
};

enum class AuthorizationEntitlement : uint8_t {
  ACTIVE = 1,
  LOCKED = 2,
  PAID_OFF = 3,
  REVOKED = 4,
};

enum class AuthorizationPurpose : uint8_t {
  INITIAL_AUTH = 1,
  AUTH_UPDATE = 2,
  QUOTA_TOPUP = 3,
  ONLINE_CHECK = 4,
};

enum class AuthorizationReason : uint8_t {
  NONE = 0,
  LEGACY_NOT_REQUIRED,
  AUTH_REQUIRED,
  ENTITLEMENT_LOCKED,
  ENTITLEMENT_REVOKED,
  QUOTA_EXHAUSTED,
  INVALID_SNAPSHOT,
  DEVICE_MISMATCH,
  VERSION_ROLLBACK,
  STORAGE_UNAVAILABLE,
  STORAGE_GENERATION_MISMATCH,
  CONNECTION_UNVERIFIED,
  AUTHORIZATION_EXPIRED,
};

inline const char* authorizationReasonCodeName(AuthorizationReason reason) {
  switch (reason) {
    case AuthorizationReason::NONE: return "NONE";
    case AuthorizationReason::LEGACY_NOT_REQUIRED: return "LEGACY_NOT_REQUIRED";
    case AuthorizationReason::AUTH_REQUIRED: return "AUTH_REQUIRED";
    case AuthorizationReason::ENTITLEMENT_LOCKED: return "ENTITLEMENT_LOCKED";
    case AuthorizationReason::ENTITLEMENT_REVOKED: return "ENTITLEMENT_REVOKED";
    case AuthorizationReason::QUOTA_EXHAUSTED: return "QUOTA_EXHAUSTED";
    case AuthorizationReason::INVALID_SNAPSHOT: return "INVALID_SNAPSHOT";
    case AuthorizationReason::DEVICE_MISMATCH: return "DEVICE_MISMATCH";
    case AuthorizationReason::VERSION_ROLLBACK: return "VERSION_ROLLBACK";
    case AuthorizationReason::STORAGE_UNAVAILABLE: return "STORAGE_UNAVAILABLE";
    case AuthorizationReason::STORAGE_GENERATION_MISMATCH:
      return "STORAGE_GENERATION_MISMATCH";
    case AuthorizationReason::CONNECTION_UNVERIFIED: return "CONNECTION_UNVERIFIED";
    case AuthorizationReason::AUTHORIZATION_EXPIRED: return "AUTHORIZATION_EXPIRED";
  }
  return "UNKNOWN";
}

// Fixed-size runtime projection. The signed COSE payload itself is not stored;
// only the validated facts needed by the device are persisted.
struct AuthorizationSnapshot {
  bool present = false;
  bool authorizationRequired = false;
  AuthorizationContractMode contractMode = AuthorizationContractMode::FULL_PAID;
  AuthorizationEntitlement entitlement = AuthorizationEntitlement::ACTIVE;
  uint64_t grantVersion = 0;
  uint64_t validFromUtc = 0;
  uint64_t validUntilUtc = 0;
  uint32_t offlineSessionLimit = 0;
  uint32_t offlineRuntimeLimitSec = 0;
  // This is the write checkpoint for offline runtime usage. It is a
  // configuration fact, not a usage counter; QUOTA_TOPUP keeps the current
  // value because that purpose deliberately omits the field.
  uint32_t offlineCheckpointIntervalSec = 300;
  char boardId[40]{};
  char grantId[48]{};
  char contractId[48]{};
  char quotaPeriodId[16]{};
  char quotaUpdateId[48]{};
};

struct AuthorizationUsage {
  uint32_t usedSessionCount = 0;
  uint32_t usedRuntimeSec = 0;
  uint64_t grantVersion = 0;
  char quotaPeriodId[16]{};
};

// Signed server time is an auxiliary fact. It is deliberately stored in its
// own record so a failed time write can never replace the authorization or
// usage baseline. It does not grant entitlement and it does not reset quota.
struct AuthorizationTimeAssist {
  bool present = false;
  uint64_t serverTimeUtc = 0;
  uint64_t responseExpiresAt = 0;
  uint64_t grantVersion = 0;
  char boardId[40]{};
  char responseId[48]{};
};

struct AuthorizationDecision {
  bool startupAllowed = true;
  bool resumeAllowed = true;
  bool offlineMeteringAllowed = false;
  AuthorizationReason reason = AuthorizationReason::LEGACY_NOT_REQUIRED;
};
