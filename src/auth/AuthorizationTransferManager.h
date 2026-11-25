#pragma once

#include <stdint.h>

#include "auth/AuthorizationService.h"
#include "auth/AuthorizationTransferContracts.h"
#include "auth/AuthorizationVerifier.h"

class AuthorizationTransferManager final : public AuthorizationTransferSink {
public:
  AuthorizationTransferManager(AuthorizationResponsePort* responsePort,
                               AuthorizationService* authorizationService)
      : responsePort_(responsePort), authorizationService_(authorizationService) {}

  void onAuthorizationFrame(const uint8_t* payload,
                            size_t length,
                            uint32_t sessionId,
                            uint16_t connectionId,
                            bool connectionIdKnown) override;
  void onAuthorizationSessionStarted(uint32_t sessionId,
                                     uint16_t connectionId,
                                     bool connectionIdKnown) override;
  void onAuthorizationTick(uint32_t nowMs) override;

private:
  static constexpr uint8_t kProtocolVersion = 1;
  static constexpr size_t kMaxPackageBytes = 2048;
  static constexpr size_t kMaxSignedPayloadBytes = 1536;
  static constexpr size_t kMaxOperationIdBytes = 64;
  static constexpr size_t kMaxMessageTypeBytes = 32;
  static constexpr uint32_t kTransferIdleTimeoutMs = 15000;
  static constexpr uint32_t kTransferMaxDurationMs = 60000;

  bool handleBegin(const uint8_t* frame, size_t length);
  bool handleChunk(const uint8_t* frame, size_t length);
  bool handleCommit(const uint8_t* frame, size_t length);
  bool handleOfflineRequest(const uint8_t* frame, size_t length);
  bool sendResult(const AuthorizationTransferResult& result);
  bool sendChallenge();
  void issueChallenge();
  bool consumePendingChallenge(const AuthorizationVerifiedMessage& message);
  bool sendReplayedOnlineCheck(const uint8_t payloadDigest[32]);
  void reset();
  void reject(const char* reasonCode);
  void expireIfNeeded(uint32_t nowMs);

  AuthorizationResponsePort* responsePort_ = nullptr;
  AuthorizationService* authorizationService_ = nullptr;
  AuthorizationVerifier verifier_{};
  uint8_t package_[kMaxPackageBytes]{};
  uint8_t expectedSha256_[32]{};
  char operationId_[kMaxOperationIdBytes + 1]{};
  char messageType_[kMaxMessageTypeBytes + 1]{};
  size_t packageLength_ = 0;
  size_t expectedLength_ = 0;
  uint32_t expectedSequence_ = 0;
  uint64_t grantVersion_ = 0;
  uint32_t sessionId_ = 0;
  uint16_t connectionId_ = 0;
  bool connectionIdKnown_ = false;
  uint32_t transferStartedAtMs_ = 0;
  uint32_t lastFrameAtMs_ = 0;
  uint32_t lastChallengeAttemptAtMs_ = 0;
  bool active_ = false;
  bool challengeSent_ = false;
  AuthorizationPendingChallenge pendingChallenge_{};
  AuthorizationOnlineCheckReplay onlineCheckReplay_{};
  uint32_t challengeSessionId_ = 0;
};
