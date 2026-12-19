#include "auth/AuthorizationService.h"

#include <string.h>

#include "auth/AuthorizationVerifier.h"
#include "core/FirmwareDeviceIdentityProvider.h"

#if defined(SW_AUTH_REQUIRED_BUILD) && !defined(SW_AUTH_TEST_KEY)
#error "SW_AUTH_REQUIRED_BUILD is restricted to the authorization test image"
#endif

namespace {
constexpr size_t kBoardIdMax = sizeof(AuthorizationSnapshot::boardId);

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

bool AuthorizationService::begin() {
  FirmwareDeviceIdentityProvider::readFromEfuse(boardId_);
  storageAvailable_ = store_.begin();
  if (storageAvailable_) {
    const bool loaded = store_.load(snapshot_, usage_);
    // Records exist but no committed pair is readable. The device cannot tell
    // whether it was locked, so it stays blocked until a newly verified
    // authorization has been saved. An interrupted write is not this case:
    // the store keeps the previous pair and reports READY.
    storageRecoveryRequired_ =
        store_.loadStatus() == AuthorizationStoreLoadStatus::GENERATION_MISMATCH;
    if (!loaded) {
      snapshot_ = AuthorizationSnapshot{};
      usage_ = AuthorizationUsage{};
    }
    store_.loadTimeAssist(timeAssist_);
  }
  connectionState_ = AuthorizationConnectionState::UNKNOWN;
  observedWaveOutputActive_ = false;
  observedWaveOutputAtMs_ = 0;
  evaluate();
  resetUsageMeter(millis());
  return storageAvailable_;
}

void AuthorizationService::beginConnectionVerification() {
  if (!snapshot_.present || !snapshot_.authorizationRequired) return;
  connectionState_ = AuthorizationConnectionState::UNKNOWN;
  evaluate();
}

bool AuthorizationService::enterOffline(uint32_t operationIdHash) {
  (void)operationIdHash;
  if (!snapshot_.present || !snapshot_.authorizationRequired) {
    return false;
  }
  const AuthorizationConnectionState previousState = connectionState_;
  connectionState_ = AuthorizationConnectionState::OFFLINE;
  evaluate();
  if (!decision_.startupAllowed || !decision_.offlineMeteringAllowed) {
    connectionState_ = previousState;
    evaluate();
    return false;
  }
  return true;
}

void AuthorizationService::onEvent(const Event& event) {
  if (event.type != EventType::WAVE_OUTPUT) return;
  // This callback can run on the I2S task. Keep it bounded and free of NVS,
  // locks and BLE work; a later runtime tick will consume this observation.
  observedWaveOutputActive_ = event.waveOutputActive;
  observedWaveOutputAtMs_ = event.ts_ms;
}

void AuthorizationService::resetUsageMeter(uint32_t nowMs) {
  AuthorizationUsageMeterBudget budget{};
  budget.sessionLimit = snapshot_.authorizationRequired
      ? snapshot_.offlineSessionLimit : 0;
  budget.runtimeLimitSec = snapshot_.authorizationRequired
      ? snapshot_.offlineRuntimeLimitSec : 0;
  budget.checkpointIntervalSec = snapshot_.authorizationRequired
      ? snapshot_.offlineCheckpointIntervalSec : 300;
  AuthorizationUsageMeterBaseline baseline{};
  baseline.usedSessionCount = usage_.usedSessionCount;
  baseline.usedRuntimeSec = usage_.usedRuntimeSec;
  usageMeter_.reset(budget, baseline, nowMs);
}

bool AuthorizationService::tick(uint32_t nowMs, bool forceCheckpoint) {
  if (!snapshot_.present || !snapshot_.authorizationRequired) return true;

  const bool offline = connectionState_ == AuthorizationConnectionState::OFFLINE;
  const bool outputActive = observedWaveOutputActive_;
  AuthorizationUsageMeterUpdate update = usageMeter_.poll(
      offline, outputActive, nowMs);
  // A transition back to ONLINE must flush a partial checkpoint even when it
  // has not reached the normal 300-second interval. This is still bounded and
  // runs outside the Wave event callback.
  if (!offline && (update.sessionStart || update.runtimeSeconds > 0)) {
    update.checkpointDue = true;
  }
  if (forceCheckpoint && (update.sessionStart || update.runtimeSeconds > 0)) {
    update.checkpointDue = true;
  }
  if (!update.checkpointDue) return true;

  AuthorizationUsage nextUsage = usage_;
  bool sessionApplied = false;
  if (update.sessionStart && nextUsage.usedSessionCount < snapshot_.offlineSessionLimit) {
    ++nextUsage.usedSessionCount;
    sessionApplied = true;
  }
  const uint32_t beforeRuntime = nextUsage.usedRuntimeSec;
  const uint32_t remainingRuntime = beforeRuntime >= snapshot_.offlineRuntimeLimitSec
      ? 0 : snapshot_.offlineRuntimeLimitSec - beforeRuntime;
  const uint32_t appliedRuntime = update.runtimeSeconds > remainingRuntime
      ? remainingRuntime : update.runtimeSeconds;
  nextUsage.usedRuntimeSec += appliedRuntime;
  if (!sessionApplied && appliedRuntime == 0) return false;
  if (!storageAvailable_ || !store_.saveUsage(nextUsage)) return false;

  usage_ = nextUsage;
  evaluate();
  if (sessionApplied) usageMeter_.acknowledgeSessionStart();
  if (appliedRuntime > 0) usageMeter_.acknowledgeRuntimeSeconds(appliedRuntime);
  return true;
}

bool AuthorizationService::boardMatches(const AuthorizationSnapshot& candidate) const {
  return boardId_.length() > 0 && candidate.boardId[0] != '\0' &&
      strncmp(candidate.boardId, boardId_.c_str(), kBoardIdMax) == 0;
}

bool AuthorizationService::authorizationExpired() const {
  // The device has no clock of its own. The only trusted time is the server
  // time of the last verified ONLINE_CHECK, which survives reboot. It can lag
  // behind the real time but never runs ahead, so a device is treated as
  // expired only when the server itself has shown a time at or past the end
  // of the authorization. Offline use past that point is bounded by the
  // offline quota instead.
  return snapshot_.validUntilUtc != 0 && timeAssist_.present &&
      timeAssist_.serverTimeUtc >= snapshot_.validUntilUtc;
}

bool AuthorizationService::offlineQuotaExhausted() const {
  return usage_.usedSessionCount >= snapshot_.offlineSessionLimit ||
      usage_.usedRuntimeSec >= snapshot_.offlineRuntimeLimitSec;
}

void AuthorizationService::evaluate() {
  decision_ = AuthorizationDecision{};
  if (storageRecoveryRequired_) {
    decision_.startupAllowed = false;
    decision_.resumeAllowed = false;
    decision_.offlineMeteringAllowed = false;
    decision_.reason = AuthorizationReason::STORAGE_GENERATION_MISMATCH;
    return;
  }
#if defined(SW_AUTH_REQUIRED_BUILD)
  // The authorization test image must never boot with an empty store. The
  // production unified image leaves this branch out and retains its legacy
  // full-paid compatibility behavior.
  if (!snapshot_.present) {
    decision_.startupAllowed = false;
    decision_.resumeAllowed = false;
    decision_.offlineMeteringAllowed = false;
    decision_.reason = AuthorizationReason::AUTH_REQUIRED;
    return;
  }
#endif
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
  if (usage_.grantVersion == 0 || usage_.grantVersion != snapshot_.grantVersion ||
      strcmp(usage_.quotaPeriodId, snapshot_.quotaPeriodId) != 0) {
    decision_.startupAllowed = false;
    decision_.resumeAllowed = false;
    decision_.reason = AuthorizationReason::INVALID_SNAPSHOT;
    return;
  }
  if (authorizationExpired()) {
    decision_.startupAllowed = false;
    decision_.resumeAllowed = false;
    decision_.reason = AuthorizationReason::AUTHORIZATION_EXPIRED;
    return;
  }
  // A managed device must complete the connection check after boot or BLE
  // reconnect before it can start. The only unsigned transition allowed here
  // is the explicit APP -> OFFLINE_REQUEST path above.
  if (connectionState_ == AuthorizationConnectionState::UNKNOWN) {
    decision_.startupAllowed = false;
    decision_.resumeAllowed = false;
    decision_.offlineMeteringAllowed = false;
    decision_.reason = AuthorizationReason::CONNECTION_UNVERIFIED;
    return;
  }
  // The offline quota limits offline use only. A connection the server has
  // just verified is never blocked by it, so a device whose offline quota is
  // used up works again as soon as it is back online.
  if (connectionState_ == AuthorizationConnectionState::OFFLINE &&
      offlineQuotaExhausted()) {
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

bool AuthorizationService::saveAppliedSnapshot(const AuthorizationSnapshot& candidate,
                                               const AuthorizationUsage& nextUsage,
                                               const char*& reasonCode) {
  if (!storageAvailable_) {
    reasonCode = "AUTH_STORAGE_UNAVAILABLE";
    decision_.reason = AuthorizationReason::STORAGE_UNAVAILABLE;
    decision_.startupAllowed = false;
    decision_.resumeAllowed = false;
    return false;
  }
  // Authorization and usage are committed as one pair. A failed or
  // interrupted second-key write leaves the previous committed pair selected
  // on reboot and is surfaced as a generation mismatch.
  if (!store_.saveSnapshotAndUsage(candidate, nextUsage)) {
    if (store_.loadStatus() == AuthorizationStoreLoadStatus::GENERATION_MISMATCH) {
      reasonCode = "STORAGE_GENERATION_MISMATCH";
      decision_.reason = AuthorizationReason::STORAGE_GENERATION_MISMATCH;
    } else {
      reasonCode = "AUTH_STORAGE_UNAVAILABLE";
      decision_.reason = AuthorizationReason::STORAGE_UNAVAILABLE;
    }
    decision_.startupAllowed = false;
    decision_.resumeAllowed = false;
    return false;
  }
  snapshot_ = candidate;
  usage_ = nextUsage;
  storageRecoveryRequired_ = false;
  evaluate();
  resetUsageMeter(millis());
  reasonCode = "NONE";
  return true;
}

bool AuthorizationService::applyVerifiedSnapshot(const AuthorizationSnapshot& candidate,
                                                 const AuthorizationUsage* usageOverride) {
  const char* ignored = "AUTH_APPLY_FAILED";
  return applyVerifiedSnapshot(candidate, usageOverride, ignored);
}

bool AuthorizationService::applyVerifiedSnapshot(const AuthorizationSnapshot& candidate,
                                                 const AuthorizationUsage* usageOverride,
                                                 const char*& reasonCode) {
  reasonCode = "AUTH_APPLY_FAILED";
  if (!tick(millis(), true)) {
    reasonCode = "AUTH_USAGE_PERSIST_FAILED";
    return false;
  }
  if (!candidate.present || !boardMatches(candidate)) {
    decision_.reason = AuthorizationReason::DEVICE_MISMATCH;
    decision_.startupAllowed = false;
    decision_.resumeAllowed = false;
    reasonCode = "AUTH_DEVICE_MISMATCH";
    return false;
  }
  if (snapshot_.present) {
    if (candidate.grantVersion < snapshot_.grantVersion) {
      decision_.reason = AuthorizationReason::VERSION_ROLLBACK;
      reasonCode = "AUTH_VERSION_ROLLBACK";
      return false;
    }
    if (candidate.grantVersion == snapshot_.grantVersion) {
      // Retransmitting the same signed grant is idempotent. A same-version
      // different grant must never overwrite the current authorization.
      if (sameSnapshot(candidate, snapshot_)) {
        if (!candidate.authorizationRequired ||
            (usage_.grantVersion == candidate.grantVersion &&
             strcmp(usage_.quotaPeriodId, candidate.quotaPeriodId) == 0)) {
          reasonCode = "NONE";
          return true;
        }
        // A same-snapshot replay must never repair a mismatched usage
        // baseline by clearing the UsageSlot. The caller needs recovery from
        // the persisted pair instead of silently losing consumed quota.
        reasonCode = "AUTH_USAGE_BASELINE_MISMATCH";
        decision_.reason = AuthorizationReason::INVALID_SNAPSHOT;
        decision_.startupAllowed = false;
        decision_.resumeAllowed = false;
        decision_.offlineMeteringAllowed = false;
        return false;
      }
      reasonCode = "AUTH_VERSION_CONFLICT";
      return false;
    }
  }
  AuthorizationUsage nextUsage = usageOverride ? *usageOverride : usage_;
  const bool newPeriod = !snapshot_.present ||
      strcmp(candidate.quotaPeriodId, snapshot_.quotaPeriodId) != 0;
  if (candidate.contractMode == AuthorizationContractMode::FULL_PAID ||
      candidate.entitlement == AuthorizationEntitlement::PAID_OFF ||
      !candidate.authorizationRequired) {
    nextUsage = AuthorizationUsage{};
  } else if (newPeriod || nextUsage.grantVersion == 0 ||
             nextUsage.grantVersion != candidate.grantVersion) {
    // AUTH_UPDATE establishes a new usage baseline when the period changes.
    // For a same-period policy/status update, retain usage rather than using
    // an authorization update as an implicit quota reset.
    if (newPeriod || nextUsage.grantVersion == 0) {
      nextUsage = AuthorizationUsage{};
    }
    nextUsage.grantVersion = candidate.grantVersion;
    strlcpy(nextUsage.quotaPeriodId, candidate.quotaPeriodId,
            sizeof(nextUsage.quotaPeriodId));
  }
  return saveAppliedSnapshot(candidate, nextUsage, reasonCode);
}

bool AuthorizationService::applyVerifiedMessage(const AuthorizationVerifiedMessage& message,
                                                const char*& reasonCode) {
  reasonCode = "AUTH_APPLY_FAILED";
  if (!storageAvailable_) {
    reasonCode = "AUTH_STORAGE_UNAVAILABLE";
    return false;
  }
  // Flush any partial offline usage before a signed update can replace the
  // UsageSlot baseline. This runs in the bounded authorization worker path,
  // never from the Wave event callback.
  if (!tick(millis(), true)) {
    reasonCode = "AUTH_USAGE_PERSIST_FAILED";
    return false;
  }
  if (message.purpose == AuthorizationPurpose::ONLINE_CHECK) {
    if (!storageAvailable_ || message.serverTimeUtc == 0 ||
        message.responseId[0] == '\0' ||
        message.responseExpiresAt < message.serverTimeUtc ||
        message.grantVersion == 0) {
      reasonCode = "AUTH_ONLINE_CHECK_INVALID";
      return false;
    }
    if (snapshot_.present && snapshot_.authorizationRequired &&
        message.grantVersion != snapshot_.grantVersion) {
      reasonCode = "AUTH_TIME_VERSION_MISMATCH";
      return false;
    }
    if (timeAssist_.present && message.grantVersion < timeAssist_.grantVersion) {
      reasonCode = "AUTH_TIME_ROLLBACK";
      return false;
    }
    if (timeAssist_.present && message.grantVersion == timeAssist_.grantVersion &&
        strcmp(message.responseId, timeAssist_.responseId) == 0) {
      // A replay of the same verified server response is still a successful
      // online observation and must restore the connection state.
      const AuthorizationConnectionState previousState = connectionState_;
      connectionState_ = AuthorizationConnectionState::ONLINE;
      evaluate();
      if (!tick(millis())) {
        connectionState_ = previousState;
        evaluate();
        reasonCode = "AUTH_USAGE_PERSIST_FAILED";
        return false;
      }
      reasonCode = "NONE";
      return true;
    }
    if (timeAssist_.present && message.grantVersion == timeAssist_.grantVersion &&
        message.serverTimeUtc < timeAssist_.serverTimeUtc) {
      reasonCode = "AUTH_TIME_ROLLBACK";
      return false;
    }
    AuthorizationTimeAssist next{};
    next.present = true;
    next.serverTimeUtc = message.serverTimeUtc;
    next.responseExpiresAt = message.responseExpiresAt;
    next.grantVersion = message.grantVersion;
    strlcpy(next.boardId, boardId_.c_str(), sizeof(next.boardId));
    strlcpy(next.responseId, message.responseId, sizeof(next.responseId));
    if (!store_.saveTimeAssist(next)) {
      reasonCode = "AUTH_STORAGE_UNAVAILABLE";
      return false;
    }
    timeAssist_ = next;
    // A verified ONLINE_CHECK is the only path that restores the online
    // state. An unsigned APP hint can only enter OFFLINE.
    const AuthorizationConnectionState previousState = connectionState_;
    connectionState_ = AuthorizationConnectionState::ONLINE;
    evaluate();
    if (!tick(millis())) {
      connectionState_ = previousState;
      evaluate();
      reasonCode = "AUTH_USAGE_PERSIST_FAILED";
      return false;
    }
    reasonCode = "NONE";
    return true;
  }
  if (message.purpose == AuthorizationPurpose::INITIAL_AUTH ||
      message.purpose == AuthorizationPurpose::AUTH_UPDATE) {
    if (!message.authorizationRequiredPresent) {
      reasonCode = "AUTH_REQUIRED_FIELD_MISSING";
      return false;
    }
    const bool applied = applyVerifiedSnapshot(message.snapshot, nullptr, reasonCode);
    if (applied) {
      // A signed grant delivered through the current BLE connection is an
      // online observation, so the device may start without waiting for a
      // second ONLINE_CHECK in the same connection.
      connectionState_ = AuthorizationConnectionState::ONLINE;
      evaluate();
    }
    return applied;
  }
  if (message.purpose != AuthorizationPurpose::QUOTA_TOPUP) {
    reasonCode = "AUTH_PURPOSE_UNSUPPORTED";
    return false;
  }
  if (!snapshot_.present || !snapshot_.authorizationRequired ||
      snapshot_.contractMode != AuthorizationContractMode::INSTALLMENT ||
      snapshot_.entitlement != AuthorizationEntitlement::ACTIVE) {
    reasonCode = "AUTH_QUOTA_NOT_ELIGIBLE";
    return false;
  }
  const AuthorizationSnapshot& candidate = message.snapshot;
  if (!boardMatches(candidate) ||
      candidate.contractMode != snapshot_.contractMode ||
      candidate.entitlement != snapshot_.entitlement ||
      strcmp(candidate.contractId, snapshot_.contractId) != 0 ||
      strcmp(candidate.quotaPeriodId, snapshot_.quotaPeriodId) != 0 ||
      candidate.offlineSessionLimit == 0 || candidate.offlineRuntimeLimitSec == 0 ||
      candidate.quotaUpdateId[0] == '\0') {
    reasonCode = "AUTH_QUOTA_PAYLOAD_INVALID";
    return false;
  }
  if (candidate.grantVersion < snapshot_.grantVersion) {
    reasonCode = "AUTH_VERSION_ROLLBACK";
    return false;
  }
  if (candidate.grantVersion == snapshot_.grantVersion) {
    if (strcmp(candidate.quotaUpdateId, snapshot_.quotaUpdateId) == 0) {
      // A duplicate quota_update_id is an idempotent replay. It must never
      // reset usage again, even when the device has consumed quota since the
      // original top-up. A mismatched usage slot is a recovery problem, not a
      // reason to grant another reset from the same signed message.
      connectionState_ = AuthorizationConnectionState::ONLINE;
      evaluate();
      reasonCode = "NONE";
      return true;
    }
    reasonCode = "AUTH_VERSION_CONFLICT";
    return false;
  }
  AuthorizationSnapshot nextSnapshot = snapshot_;
  nextSnapshot.grantId[0] = '\0';
  strlcpy(nextSnapshot.grantId, candidate.grantId, sizeof(nextSnapshot.grantId));
  nextSnapshot.grantVersion = candidate.grantVersion;
  nextSnapshot.offlineSessionLimit = candidate.offlineSessionLimit;
  nextSnapshot.offlineRuntimeLimitSec = candidate.offlineRuntimeLimitSec;
  strlcpy(nextSnapshot.quotaUpdateId, candidate.quotaUpdateId,
          sizeof(nextSnapshot.quotaUpdateId));
  AuthorizationUsage nextUsage{};
  nextUsage.grantVersion = nextSnapshot.grantVersion;
  strlcpy(nextUsage.quotaPeriodId, nextSnapshot.quotaPeriodId,
          sizeof(nextUsage.quotaPeriodId));
  const bool applied = saveAppliedSnapshot(nextSnapshot, nextUsage, reasonCode);
  if (applied) {
    connectionState_ = AuthorizationConnectionState::ONLINE;
    evaluate();
  }
  return applied;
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
  AuthorizationUsage nextUsage = usage_;
  nextUsage.usedRuntimeSec = nextTotal > snapshot_.offlineRuntimeLimitSec
      ? snapshot_.offlineRuntimeLimitSec : static_cast<uint32_t>(nextTotal);
  if (!store_.saveUsage(nextUsage)) return false;
  usage_ = nextUsage;
  evaluate();
  return true;
}
