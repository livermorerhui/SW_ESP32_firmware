#pragma once

#include <Arduino.h>
#include <stdint.h>
#include <string.h>

enum class AuthorizationFrameType : uint8_t {
  BEGIN = 1,
  CHUNK = 2,
  COMMIT = 3,
  OFFLINE_REQUEST = 4,
};

enum class AuthorizationAckType : uint8_t {
  ACK = 0x80,
  NACK = 0x81,
  CHALLENGE = 0x82,
};

class AuthorizationTransferSink {
public:
  virtual void onAuthorizationSessionStarted(uint32_t sessionId,
                                              uint16_t connectionId,
                                              bool connectionIdKnown) {
    (void)sessionId;
    (void)connectionId;
    (void)connectionIdKnown;
  }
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
  // `applied` describes the runtime state transition. It is intentionally
  // independent from `persisted`: OFFLINE_REQUEST can enter OFFLINE without
  // writing NVS, while signed authorization messages require persistence.
  bool applied = false;
  bool persisted = false;
  const char* reasonCode = "AUTH_TRANSFER_INVALID";
  const char* actualState = "UNKNOWN";
  uint64_t grantVersion = 0;
  uint32_t usedSessionCount = 0;
  uint32_t usedRuntimeSec = 0;
};

// A bounded, connection-scoped replay record for ONLINE_CHECK.  The APP may
// retransmit the exact signed package when the final ACK is lost.  The record
// lets the transfer layer return the original result before consuming the new
// challenge, while a different operation or payload still has to satisfy the
// current challenge.  It is deliberately RAM-only: a reconnect starts a new
// challenge and a new operation, so this record never becomes a second
// authorization store or an extra NVS write path.
class AuthorizationOnlineCheckReplay final {
public:
  static constexpr size_t kOperationIdBytes = 64;
  static constexpr size_t kReasonBytes = 63;
  static constexpr size_t kStateBytes = 31;

  void clear() { record_ = Record{}; }

  bool matches(uint32_t sessionId,
               const char* operationId,
               const uint8_t payloadDigest[32]) const {
    if (!record_.valid || record_.sessionId != sessionId || !operationId ||
        !payloadDigest || strncmp(record_.operationId, operationId,
                                  kOperationIdBytes + 1) != 0) {
      return false;
    }
    uint8_t difference = 0;
    for (size_t i = 0; i < sizeof(record_.payloadDigest); ++i) {
      difference |= static_cast<uint8_t>(record_.payloadDigest[i] ^ payloadDigest[i]);
    }
    return difference == 0;
  }

  void remember(uint32_t sessionId,
                const char* operationId,
                const uint8_t payloadDigest[32],
                const AuthorizationTransferResult& result) {
    clear();
    if (!operationId || !payloadDigest) return;
    record_.valid = true;
    record_.sessionId = sessionId;
    copyText(record_.operationId, sizeof(record_.operationId), operationId);
    memcpy(record_.payloadDigest, payloadDigest, sizeof(record_.payloadDigest));
    record_.accepted = result.accepted;
    record_.applied = result.applied;
    record_.persisted = result.persisted;
    record_.grantVersion = result.grantVersion;
    record_.usedSessionCount = result.usedSessionCount;
    record_.usedRuntimeSec = result.usedRuntimeSec;
    copyText(record_.reasonCode, sizeof(record_.reasonCode), result.reasonCode);
    copyText(record_.actualState, sizeof(record_.actualState), result.actualState);
  }

  AuthorizationTransferResult result() const {
    AuthorizationTransferResult value{};
    value.accepted = record_.accepted;
    value.applied = record_.applied;
    value.persisted = record_.persisted;
    value.reasonCode = record_.reasonCode;
    value.actualState = record_.actualState;
    value.grantVersion = record_.grantVersion;
    value.usedSessionCount = record_.usedSessionCount;
    value.usedRuntimeSec = record_.usedRuntimeSec;
    return value;
  }

private:
  struct Record {
    bool valid = false;
    uint32_t sessionId = 0;
    char operationId[kOperationIdBytes + 1]{};
    uint8_t payloadDigest[32]{};
    bool accepted = false;
    bool applied = false;
    bool persisted = false;
    uint64_t grantVersion = 0;
    uint32_t usedSessionCount = 0;
    uint32_t usedRuntimeSec = 0;
    char reasonCode[kReasonBytes + 1]{};
    char actualState[kStateBytes + 1]{};
  };

  static void copyText(char* destination, size_t capacity, const char* source) {
    if (!destination || capacity == 0) return;
    if (!source) {
      destination[0] = '\0';
      return;
    }
    strncpy(destination, source, capacity - 1);
    destination[capacity - 1] = '\0';
  }

  Record record_{};
};

class AuthorizationChallengeFrameCodec final {
public:
  static constexpr size_t kChallengeBytes = 32;

  static size_t encode(const uint8_t* challenge,
                       size_t challengeLength,
                       uint32_t sessionId,
                       uint8_t* output,
                       size_t capacity) {
    if (!challenge || challengeLength != kChallengeBytes || !output) return 0;
    constexpr size_t kRequired = 1 + 1 + 1 + kChallengeBytes + 4;
    if (capacity < kRequired) return 0;
    size_t offset = 0;
    output[offset++] = 1;
    output[offset++] = static_cast<uint8_t>(AuthorizationAckType::CHALLENGE);
    output[offset++] = static_cast<uint8_t>(challengeLength);
    for (size_t i = 0; i < challengeLength; ++i) output[offset++] = challenge[i];
    output[offset++] = static_cast<uint8_t>((sessionId >> 24) & 0xffu);
    output[offset++] = static_cast<uint8_t>((sessionId >> 16) & 0xffu);
    output[offset++] = static_cast<uint8_t>((sessionId >> 8) & 0xffu);
    output[offset++] = static_cast<uint8_t>(sessionId & 0xffu);
    return offset;
  }
};

// Small, platform-independent pending state used by the transfer manager and
// host tests. Consumption is constant-time and clears the challenge.
class AuthorizationPendingChallenge final {
public:
  static constexpr size_t kBytes = AuthorizationChallengeFrameCodec::kChallengeBytes;

  bool begin(const uint8_t* challenge, size_t length, uint32_t sessionId) {
    if (!challenge || length != kBytes) return false;
    for (size_t i = 0; i < kBytes; ++i) bytes_[i] = challenge[i];
    sessionId_ = sessionId;
    pending_ = true;
    return true;
  }

  bool consume(const uint8_t* response, size_t length, uint32_t sessionId) {
    if (!pending_ || !response || length != kBytes || sessionId != sessionId_) return false;
    uint8_t difference = 0;
    for (size_t i = 0; i < kBytes; ++i) difference |= static_cast<uint8_t>(bytes_[i] ^ response[i]);
    if (difference != 0) return false;
    clear();
    return true;
  }

  bool pending() const { return pending_; }
  const uint8_t* bytes() const { return bytes_; }
  void clear() {
    for (size_t i = 0; i < kBytes; ++i) bytes_[i] = 0;
    sessionId_ = 0;
    pending_ = false;
  }

private:
  uint8_t bytes_[kBytes]{};
  uint32_t sessionId_ = 0;
  bool pending_ = false;
};

// Stable binary ACK/NACK encoder shared by the firmware transfer manager and
// host-side contract tests. The existing WAVE text protocol is not involved.
class AuthorizationAckFrameCodec final {
public:
  static constexpr size_t kMaxOperationIdBytes = 64;
  static constexpr size_t kMaxReasonBytes = 63;
  static constexpr size_t kMaxStateBytes = 31;
  static constexpr uint8_t kLegacyProtocolVersion = 1;
  static constexpr uint8_t kProtocolVersion = 2;

  static size_t encode(const char* operationId,
                       const AuthorizationTransferResult& result,
                       uint8_t* output,
                       size_t capacity) {
    if (!output) return 0;
    const size_t operationLength = boundedLength(operationId, kMaxOperationIdBytes);
    const char* reason = result.reasonCode ? result.reasonCode : "UNKNOWN";
    const char* state = result.actualState ? result.actualState : "UNKNOWN";
    const size_t reasonLength = boundedLength(reason, kMaxReasonBytes);
    const size_t stateLength = boundedLength(state, kMaxStateBytes);
    const size_t required = 1 + 1 + 1 + 1 + 1 + operationLength +
        1 + reasonLength + 1 + stateLength + 8 + 4 + 4;
    if (required > capacity) return 0;

    size_t offset = 0;
    // The APP keeps accepting kLegacyProtocolVersion and treats the missing
    // usage fields as zero while new firmware reports the v2 fields below.
    output[offset++] = kProtocolVersion;
    output[offset++] = static_cast<uint8_t>(result.accepted
        ? AuthorizationAckType::ACK : AuthorizationAckType::NACK);
    output[offset++] = result.applied ? 1 : 0;
    output[offset++] = result.persisted ? 1 : 0;
    output[offset++] = static_cast<uint8_t>(operationLength);
    if (operationLength > 0) {
      copyBytes(output + offset, operationId, operationLength);
      offset += operationLength;
    }
    output[offset++] = static_cast<uint8_t>(reasonLength);
    copyBytes(output + offset, reason, reasonLength);
    offset += reasonLength;
    output[offset++] = static_cast<uint8_t>(stateLength);
    copyBytes(output + offset, state, stateLength);
    offset += stateLength;
    writeU64(output + offset, result.grantVersion);
    offset += 8;
    writeU32(output + offset, result.usedSessionCount);
    offset += 4;
    writeU32(output + offset, result.usedRuntimeSec);
    return offset + 4;
  }

private:
  static size_t boundedLength(const char* value, size_t maximum) {
    if (!value) return 0;
    size_t length = 0;
    while (length < maximum && value[length] != '\0') ++length;
    return length;
  }

  static void copyBytes(uint8_t* destination, const char* source, size_t length) {
    for (size_t i = 0; i < length; ++i) {
      destination[i] = static_cast<uint8_t>(source[i]);
    }
  }

  static void writeU64(uint8_t* destination, uint64_t value) {
    for (int i = 7; i >= 0; --i) {
      destination[i] = static_cast<uint8_t>(value & 0xffu);
      value >>= 8;
    }
  }

  static void writeU32(uint8_t* destination, uint32_t value) {
    for (int i = 3; i >= 0; --i) {
      destination[i] = static_cast<uint8_t>(value & 0xffu);
      value >>= 8;
    }
  }
};

class AuthorizationResponsePort {
public:
  virtual bool sendAuthorizationResponse(const uint8_t* payload, size_t length) = 0;
  virtual ~AuthorizationResponsePort() = default;
};
