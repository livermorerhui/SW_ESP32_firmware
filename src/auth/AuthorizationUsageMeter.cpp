#include "auth/AuthorizationUsageMeter.h"

#include <limits.h>

void AuthorizationUsageMeter::reset(const AuthorizationUsageMeterBudget& budget,
                                    const AuthorizationUsageMeterBaseline& baseline,
                                    uint32_t nowMs) {
  budget_ = budget;
  if (budget_.checkpointIntervalSec == 0) budget_.checkpointIntervalSec = 300;
  baseline_ = baseline;
  pendingRuntimeSeconds_ = 0;
  runtimeRemainderMs_ = 0;
  lastPollMs_ = nowMs;
  initialized_ = true;
  previousOffline_ = false;
  previousOutputActive_ = false;
  pendingSessionStart_ = false;
}

uint32_t AuthorizationUsageMeter::elapsedMs(uint32_t nowMs, uint32_t thenMs) {
  const uint32_t delta = nowMs - thenMs;
  // Preserve uint32 millis() wrap handling while rejecting a large backwards
  // jump/reset as elapsed runtime.
  return delta <= (UINT32_MAX / 2U) ? delta : 0;
}

AuthorizationUsageMeterUpdate AuthorizationUsageMeter::poll(bool offline,
                                                             bool outputActive,
                                                             uint32_t nowMs) {
  AuthorizationUsageMeterUpdate update{};
  if (!initialized_) return update;

  const uint32_t deltaMs = elapsedMs(nowMs, lastPollMs_);
  lastPollMs_ = nowMs;
  const bool wasOffline = previousOffline_;

  const bool sessionBegan = offline && outputActive &&
      (!previousOffline_ || !previousOutputActive_);
  if (sessionBegan) pendingSessionStart_ = true;

  if (previousOffline_ && previousOutputActive_) {
    const uint64_t accumulatedMs =
        static_cast<uint64_t>(runtimeRemainderMs_) + deltaMs;
    const uint32_t wholeSeconds = static_cast<uint32_t>(accumulatedMs / 1000U);
    runtimeRemainderMs_ = static_cast<uint32_t>(accumulatedMs % 1000U);
    const uint64_t pending = static_cast<uint64_t>(pendingRuntimeSeconds_) + wholeSeconds;
    const uint32_t remaining = baseline_.usedRuntimeSec >= budget_.runtimeLimitSec
        ? 0 : budget_.runtimeLimitSec - baseline_.usedRuntimeSec;
    pendingRuntimeSeconds_ = pending > remaining
        ? remaining : static_cast<uint32_t>(pending);
  } else if (!(offline && outputActive)) {
    // Do not carry sub-second runtime across a stopped/offline interval.
    runtimeRemainderMs_ = 0;
  }

  previousOffline_ = offline;
  previousOutputActive_ = outputActive;

  update.sessionStart = pendingSessionStart_;
  update.runtimeSeconds = pendingRuntimeSeconds_;
  update.checkpointDue = pendingSessionStart_ ||
      pendingRuntimeSeconds_ >= budget_.checkpointIntervalSec ||
      (!outputActive && pendingRuntimeSeconds_ > 0) ||
      (wasOffline && !offline && pendingRuntimeSeconds_ > 0);
  return update;
}

void AuthorizationUsageMeter::acknowledgeSessionStart() {
  if (!pendingSessionStart_) return;
  pendingSessionStart_ = false;
  if (baseline_.usedSessionCount < budget_.sessionLimit) {
    ++baseline_.usedSessionCount;
  }
}

void AuthorizationUsageMeter::acknowledgeRuntimeSeconds(uint32_t seconds) {
  if (seconds == 0) return;
  const uint32_t remaining = baseline_.usedRuntimeSec >= budget_.runtimeLimitSec
      ? 0 : budget_.runtimeLimitSec - baseline_.usedRuntimeSec;
  const uint32_t applied = seconds > remaining ? remaining : seconds;
  baseline_.usedRuntimeSec += applied;
  if (applied >= pendingRuntimeSeconds_) pendingRuntimeSeconds_ = 0;
  else pendingRuntimeSeconds_ -= applied;
}
