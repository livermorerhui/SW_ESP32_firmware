#pragma once

#include <stdint.h>

// Pure runtime accounting boundary. The meter does not know BLE, NVS or the
// Wave task; its caller supplies the observed APP/firmware state and decides
// when to persist the returned checkpoint.
struct AuthorizationUsageMeterBudget {
  uint32_t sessionLimit = 0;
  uint32_t runtimeLimitSec = 0;
  uint32_t checkpointIntervalSec = 300;
};

struct AuthorizationUsageMeterBaseline {
  uint32_t usedSessionCount = 0;
  uint32_t usedRuntimeSec = 0;
};

struct AuthorizationUsageMeterUpdate {
  bool sessionStart = false;
  uint32_t runtimeSeconds = 0;
  bool checkpointDue = false;
};

class AuthorizationUsageMeter final {
public:
  void reset(const AuthorizationUsageMeterBudget& budget,
             const AuthorizationUsageMeterBaseline& baseline,
             uint32_t nowMs);

  // Poll from a non-real-time owner (for example the main loop or an
  // authorization worker). Event callbacks must only publish facts.
  AuthorizationUsageMeterUpdate poll(bool offline,
                                     bool outputActive,
                                     uint32_t nowMs);

  // The caller invokes this only after the corresponding UsageSlot write and
  // read-back succeed. Failed persistence leaves the pending update intact so
  // a later poll can retry it.
  void acknowledgeSessionStart();
  void acknowledgeRuntimeSeconds(uint32_t seconds);

  uint32_t pendingRuntimeSeconds() const { return pendingRuntimeSeconds_; }
  bool pendingSessionStart() const { return pendingSessionStart_; }

private:
  static uint32_t elapsedMs(uint32_t nowMs, uint32_t thenMs);

  AuthorizationUsageMeterBudget budget_{};
  AuthorizationUsageMeterBaseline baseline_{};
  uint32_t pendingRuntimeSeconds_ = 0;
  uint32_t runtimeRemainderMs_ = 0;
  uint32_t lastPollMs_ = 0;
  bool initialized_ = false;
  bool previousOffline_ = false;
  bool previousOutputActive_ = false;
  bool pendingSessionStart_ = false;
};
