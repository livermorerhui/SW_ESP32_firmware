#pragma once

#include <stdint.h>

#include "auth/AuthorizationTransferContracts.h"
#include "transport/ble/BleTransport.h"

class AuthorizationTransferManager final : public AuthorizationTransferSink {
public:
  explicit AuthorizationTransferManager(AuthorizationResponsePort* responsePort)
      : responsePort_(responsePort) {}

  void onAuthorizationFrame(const uint8_t* payload,
                            size_t length,
                            uint32_t sessionId,
                            uint16_t connectionId,
                            bool connectionIdKnown) override;

private:
  static constexpr uint8_t kProtocolVersion = 1;
  static constexpr size_t kMaxPackageBytes = 2048;
  static constexpr size_t kMaxSignedPayloadBytes = 1536;
  static constexpr size_t kMaxOperationIdBytes = 64;
  static constexpr size_t kMaxMessageTypeBytes = 32;

  bool handleBegin(const uint8_t* frame, size_t length);
  bool handleChunk(const uint8_t* frame, size_t length);
  bool handleCommit(const uint8_t* frame, size_t length);
  bool sendResult(const AuthorizationTransferResult& result);
  void reset();
  void reject(const char* reasonCode);

  AuthorizationResponsePort* responsePort_ = nullptr;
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
  bool active_ = false;
};
