#pragma once

#include "auth/AuthorizationStatePort.h"
#include "auth/AuthorizationStore.h"
#include "auth/AuthorizationTypes.h"

struct AuthorizationVerifiedMessage;

class AuthorizationService final : public AuthorizationStatePort {
public:
  bool begin();

  bool startupAllowed() const override { return decision_.startupAllowed; }
  bool authorizationRequired() const override { return snapshot_.authorizationRequired; }
  const char* authorizationReasonCode() const override {
    return authorizationReasonCodeName(decision_.reason);
  }

  const AuthorizationSnapshot& snapshot() const { return snapshot_; }
  const AuthorizationUsage& usage() const { return usage_; }
  const AuthorizationTimeAssist& timeAssist() const { return timeAssist_; }
  const AuthorizationDecision& decision() const { return decision_; }
  const char* boardId() const { return boardId_.c_str(); }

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
  bool boardMatches(const AuthorizationSnapshot& candidate) const;
  bool saveAppliedSnapshot(const AuthorizationSnapshot& candidate,
                           const AuthorizationUsage& nextUsage,
                           const char*& reasonCode);

  AuthorizationStore store_;
  AuthorizationSnapshot snapshot_{};
  AuthorizationUsage usage_{};
  AuthorizationTimeAssist timeAssist_{};
  AuthorizationDecision decision_{};
  String boardId_;
  bool storageAvailable_ = false;
};
