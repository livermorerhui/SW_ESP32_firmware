#include "auth/AuthorizationService.h"

#include <string.h>

#include "core/FirmwareDeviceIdentityProvider.h"

namespace {
constexpr size_t kBoardIdMax = sizeof(AuthorizationSnapshot::boardId);
}

bool AuthorizationService::begin() {
  FirmwareDeviceIdentityProvider::readFromEfuse(boardId_);
  storageAvailable_ = store_.begin();
  if (storageAvailable_) store_.load(snapshot_, usage_);
  evaluate();
  return storageAvailable_;
}

bool AuthorizationService::boardMatches(const AuthorizationSnapshot& candidate) const {
  return boardId_.length() > 0 && candidate.boardId[0] != '\0' &&
      strncmp(candidate.boardId, boardId_.c_str(), kBoardIdMax) == 0;
}

void AuthorizationService::evaluate() {
  decision_ = AuthorizationDecision{};
  // No snapshot is the compatibility state for already-sold full-paid
  // devices. It must not suddenly become locked after new firmware ships.
  if (!snapshot_.present || !snapshot_.authorizationRequired) {
    decision_.startupAllowed = true;
    decision_.resumeAllowed = true;
    decision_.offlineMeteringAllowed = false;
    decision_.reason = AuthorizationReason::LEGACY_NOT_REQUIRED;
    return;
  }
  if (!boardMatches(snapshot_)) {
    decision_.startupAllowed = false;
    decision_.resumeAllowed = false;
    decision_.reason = AuthorizationReason::DEVICE_MISMATCH;
    return;
  }
  if (snapshot_.entitlement == AuthorizationEntitlement::LOCKED) {
    decision_.startupAllowed = false;
    decision_.resumeAllowed = false;
    decision_.reason = AuthorizationReason::ENTITLEMENT_LOCKED;
    return;
  }
  if (snapshot_.entitlement == AuthorizationEntitlement::REVOKED) {
    decision_.startupAllowed = false;
    decision_.resumeAllowed = false;
    decision_.reason = AuthorizationReason::ENTITLEMENT_REVOKED;
    return;
  }
  if (snapshot_.entitlement != AuthorizationEntitlement::ACTIVE ||
      snapshot_.contractMode != AuthorizationContractMode::INSTALLMENT) {
    decision_.startupAllowed = false;
    decision_.resumeAllowed = false;
    decision_.reason = AuthorizationReason::INVALID_SNAPSHOT;
    return;
  }
  if (usage_.grantVersion != 0 && usage_.grantVersion != snapshot_.grantVersion) {
    decision_.startupAllowed = false;
    decision_.resumeAllowed = false;
    decision_.reason = AuthorizationReason::INVALID_SNAPSHOT;
    return;
  }
  if (usage_.usedSessionCount >= snapshot_.offlineSessionLimit ||
      usage_.usedRuntimeSec >= snapshot_.offlineRuntimeLimitSec) {
    decision_.startupAllowed = false;
    decision_.resumeAllowed = false;
    decision_.reason = AuthorizationReason::QUOTA_EXHAUSTED;
    return;
  }
  decision_.startupAllowed = true;
  decision_.resumeAllowed = true;
  decision_.offlineMeteringAllowed = true;
  decision_.reason = AuthorizationReason::NONE;
}

bool AuthorizationService::applyVerifiedSnapshot(const AuthorizationSnapshot& candidate,
                                                 const AuthorizationUsage* usageOverride) {
  if (!storageAvailable_ || !candidate.present || !boardMatches(candidate)) {
    decision_.reason = !boardMatches(candidate)
        ? AuthorizationReason::DEVICE_MISMATCH
        : AuthorizationReason::STORAGE_UNAVAILABLE;
    decision_.startupAllowed = false;
    decision_.resumeAllowed = false;
    return false;
  }
  if (snapshot_.present && candidate.grantVersion < snapshot_.grantVersion) {
    decision_.reason = AuthorizationReason::VERSION_ROLLBACK;
    return false;
  }
  AuthorizationUsage nextUsage = usageOverride ? *usageOverride : usage_;
  if (candidate.contractMode == AuthorizationContractMode::FULL_PAID ||
      candidate.entitlement == AuthorizationEntitlement::PAID_OFF ||
      !candidate.authorizationRequired) {
    nextUsage = AuthorizationUsage{};
  } else if (nextUsage.grantVersion == 0) {
    nextUsage.grantVersion = candidate.grantVersion;
    strlcpy(nextUsage.quotaPeriodId, candidate.quotaPeriodId,
            sizeof(nextUsage.quotaPeriodId));
  }
  if (!store_.saveSnapshot(candidate) || !store_.saveUsage(nextUsage)) {
    decision_.reason = AuthorizationReason::STORAGE_UNAVAILABLE;
    decision_.startupAllowed = false;
    decision_.resumeAllowed = false;
    return false;
  }
  snapshot_ = candidate;
  usage_ = nextUsage;
  evaluate();
  return true;
}

bool AuthorizationService::recordOfflineSessionStart() {
  if (!decision_.offlineMeteringAllowed || !decision_.startupAllowed) return false;
  if (usage_.usedSessionCount >= snapshot_.offlineSessionLimit) {
    evaluate();
    return false;
  }
  AuthorizationUsage next = usage_;
  ++next.usedSessionCount;
  if (!store_.saveUsage(next)) return false;
  usage_ = next;
  evaluate();
  return true;
}

bool AuthorizationService::recordOfflineRuntimeSeconds(uint32_t seconds) {
  if (!decision_.offlineMeteringAllowed || seconds == 0) return false;
  const uint64_t nextTotal = static_cast<uint64_t>(usage_.usedRuntimeSec) + seconds;
  usage_.usedRuntimeSec = nextTotal > snapshot_.offlineRuntimeLimitSec
      ? snapshot_.offlineRuntimeLimitSec : static_cast<uint32_t>(nextTotal);
  if (!store_.saveUsage(usage_)) return false;
  evaluate();
  return true;
}
