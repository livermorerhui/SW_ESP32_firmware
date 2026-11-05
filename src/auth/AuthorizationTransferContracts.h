#pragma once

#include <Arduino.h>
#include <stdint.h>

enum class AuthorizationFrameType : uint8_t {
  BEGIN = 1,
  CHUNK = 2,
  COMMIT = 3,
  OFFLINE_REQUEST = 4,
};

enum class AuthorizationAckType : uint8_t {
  ACK = 0x80,
  NACK = 0x81,
};

class AuthorizationTransferSink {
public:
  virtual void onAuthorizationFrame(const uint8_t* payload,
                                    size_t length,
                                    uint32_t sessionId,
                                    uint16_t connectionId,
                                    bool connectionIdKnown) = 0;
  // Called from the BLE control task so a bounded transfer cannot reserve
  // the reassembly buffer indefinitely when the peer stops sending frames.
  virtual void onAuthorizationTick(uint32_t nowMs) { (void)nowMs; }
  virtual ~AuthorizationTransferSink() = default;
};

struct AuthorizationTransferResult {
  bool accepted = false;
  bool persisted = false;
  const char* reasonCode = "AUTH_TRANSFER_INVALID";
  const char* actualState = "UNKNOWN";
  uint64_t grantVersion = 0;
};

class AuthorizationResponsePort {
public:
  virtual bool sendAuthorizationResponse(const uint8_t* payload, size_t length) = 0;
  virtual ~AuthorizationResponsePort() = default;
};
