#pragma once

#include "auth/AuthorizationStatePort.h"
#include "auth/AuthorizationConnectionStatePort.h"
#include "auth/AuthorizationStore.h"
#include "auth/AuthorizationTypes.h"
#include "auth/AuthorizationUsageMeter.h"
#include "core/EventBus.h"

struct AuthorizationVerifiedMessage;

class AuthorizationService final : public AuthorizationStatePort,
                                  public AuthorizationConnectionStatePort,
                                  public EventSink {
public:
  bool begin();

  bool startupAllowed() const override { return decision_.startupAllowed; }
  bool runtimeAllowed() const override { return decision_.startupAllowed; }
  bool authorizationRequired() const override {
#if defined(SW_AUTH_REQUIRED_BUILD)
    return !snapshot_.present || snapshot_.authorizationRequired;
#else
    return snapshot_.authorizationRequired;
#endif
  }
  const char* authorizationReasonCode() const override {
    return authorizationReasonCodeName(decision_.reason);
  }
  const char* runtimeReasonCode() const override {
    return authorizationReasonCodeName(decision_.reason);
  }

  const AuthorizationSnapshot& snapshot() const { return snapshot_; }
  const AuthorizationUsage& usage() const { return usage_; }
  const AuthorizationTimeAssist& timeAssist() const { return timeAssist_; }
  const AuthorizationDecision& decision() const { return decision_; }
  const char* boardId() const { return boardId_.c_str(); }
  AuthorizationConnectionState connectionState() const override { return connectionState_; }

  // Every BLE session starts unverified for an authorization-managed device.
  // The APP must complete ONLINE_CHECK or receive an accepted OFFLINE_REQUEST
  // before the start gate becomes usable again. Legacy full-paid snapshots
  // remain compatible because they do not require authorization.
  void beginConnectionVerification();

  // Network reachability is reported by APP. It is intentionally not used to
  // grant service; it only opens the future offline-metering boundary.
  bool enterOffline(uint32_t operationIdHash) override;

  // EventSink observes the WaveModule's actual output boundary. It only
  // records a lightweight fact; it never writes NVS or stops the wave task.
  void onEvent(const Event& event) override;

  // Bounded non-real-time poll. The main loop or a future authorization worker
  // calls this; only checkpointDue causes a UsageSlot write.
  bool tick(uint32_t nowMs, bool forceCheckpoint = false);

  // Applies a message only after AuthorizationVerifier has checked the
  // signature, canonical payload, device binding and purpose-specific fields.
  // The reason is returned separately so the BLE transport can report a
  // precise NACK without manufacturing a safety fault.
  bool applyVerifiedMessage(const AuthorizationVerifiedMessage& message,
                            const char*& reasonCode);

  // Post-verification application boundary. The COSE verifier and BLE
  // transfer manager call this only after device binding, signature, version,
  // purpose and payload validation have succeeded.
  bool applyVerifiedSnapshot(const AuthorizationSnapshot& candidate,
                             const AuthorizationUsage* usageOverride = nullptr);
  bool applyVerifiedSnapshot(const AuthorizationSnapshot& candidate,
                             const AuthorizationUsage* usageOverride,
                             const char*& reasonCode);
  bool recordOfflineSessionStart();
  bool recordOfflineRuntimeSeconds(uint32_t seconds);

private:
  void evaluate();
  bool authorizationExpired() const;
  bool offlineQuotaExhausted() const;
  bool boardMatches(const AuthorizationSnapshot& candidate) const;
  bool saveAppliedSnapshot(const AuthorizationSnapshot& candidate,
                           const AuthorizationUsage& nextUsage,
                           const char*& reasonCode);
  void resetUsageMeter(uint32_t nowMs);

  AuthorizationStore store_;
  AuthorizationSnapshot snapshot_{};
  AuthorizationUsage usage_{};
  AuthorizationUsageMeter usageMeter_{};
  AuthorizationTimeAssist timeAssist_{};
  AuthorizationConnectionState connectionState_ = AuthorizationConnectionState::UNKNOWN;
  volatile bool observedWaveOutputActive_ = false;
  volatile uint32_t observedWaveOutputAtMs_ = 0;
  AuthorizationDecision decision_{};
  String boardId_;
  bool storageAvailable_ = false;
  bool storageRecoveryRequired_ = false;
};
