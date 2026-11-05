#pragma once

#include "auth/AuthorizationStatePort.h"
#include "auth/AuthorizationStore.h"
#include "auth/AuthorizationTypes.h"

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
  const AuthorizationDecision& decision() const { return decision_; }

  // Post-verification application boundary. The COSE verifier and BLE
  // transfer manager call this only after device binding, signature, version,
  // purpose and payload validation have succeeded.
  bool applyVerifiedSnapshot(const AuthorizationSnapshot& candidate,
                             const AuthorizationUsage* usageOverride = nullptr);
  bool recordOfflineSessionStart();
  bool recordOfflineRuntimeSeconds(uint32_t seconds);

private:
  void evaluate();
  bool boardMatches(const AuthorizationSnapshot& candidate) const;

  AuthorizationStore store_;
  AuthorizationSnapshot snapshot_{};
  AuthorizationUsage usage_{};
  AuthorizationDecision decision_{};
  String boardId_;
  bool storageAvailable_ = false;
};
