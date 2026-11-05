#include "auth/AuthorizationTransferManager.h"

#include <mbedtls/sha256.h>
#include <string.h>

namespace {
uint32_t readU32(const uint8_t* value) {
  return (static_cast<uint32_t>(value[0]) << 24) |
      (static_cast<uint32_t>(value[1]) << 16) |
      (static_cast<uint32_t>(value[2]) << 8) |
      static_cast<uint32_t>(value[3]);
}

uint64_t readU64(const uint8_t* value) {
  uint64_t result = 0;
  for (uint8_t i = 0; i < 8; ++i) result = (result << 8) | value[i];
  return result;
}

void writeU64(uint8_t* value, uint64_t number) {
  for (int i = 7; i >= 0; --i) {
    value[i] = static_cast<uint8_t>(number & 0xffu);
    number >>= 8;
  }
}
}

void AuthorizationTransferManager::reset() {
  active_ = false;
  packageLength_ = 0;
  expectedLength_ = 0;
  expectedSequence_ = 0;
  grantVersion_ = 0;
  sessionId_ = 0;
  connectionId_ = 0;
  connectionIdKnown_ = false;
  memset(expectedSha256_, 0, sizeof(expectedSha256_));
  memset(operationId_, 0, sizeof(operationId_));
  memset(messageType_, 0, sizeof(messageType_));
}

void AuthorizationTransferManager::reject(const char* reasonCode) {
  AuthorizationTransferResult result{};
  result.accepted = false;
  result.persisted = false;
  result.reasonCode = reasonCode;
  result.grantVersion = grantVersion_;
  sendResult(result);
  reset();
}

bool AuthorizationTransferManager::sendResult(const AuthorizationTransferResult& result) {
  if (!responsePort_) return false;
  const size_t operationLength = strnlen(operationId_, kMaxOperationIdBytes);
  const size_t reasonLength = strnlen(result.reasonCode ? result.reasonCode : "UNKNOWN",
                                      63);
  uint8_t frame[160]{};
  size_t offset = 0;
  frame[offset++] = kProtocolVersion;
  frame[offset++] = static_cast<uint8_t>(result.accepted
      ? AuthorizationAckType::ACK : AuthorizationAckType::NACK);
  frame[offset++] = result.persisted ? 1 : 0;
  frame[offset++] = static_cast<uint8_t>(operationLength);
  memcpy(frame + offset, operationId_, operationLength);
  offset += operationLength;
  frame[offset++] = static_cast<uint8_t>(reasonLength);
  memcpy(frame + offset, result.reasonCode, reasonLength);
  offset += reasonLength;
  writeU64(frame + offset, result.grantVersion);
  offset += 8;
  return responsePort_->sendAuthorizationResponse(frame, offset);
}

bool AuthorizationTransferManager::handleBegin(const uint8_t* frame, size_t length) {
  // version, type, op_len, op, message_type_len, message_type, total, grant, sha256
  if (length < 2 + 1 + 1 + 4 + 8 + 32) {
    reject("AUTH_BEGIN_INVALID");
    return false;
  }
  size_t offset = 2;
  const uint8_t operationLength = frame[offset++];
  if (operationLength == 0 || operationLength > kMaxOperationIdBytes ||
      offset + operationLength + 1 > length) {
    reject("AUTH_OPERATION_INVALID");
    return false;
  }
  memcpy(operationId_, frame + offset, operationLength);
  operationId_[operationLength] = '\0';
  offset += operationLength;
  const uint8_t messageTypeLength = frame[offset++];
  if (messageTypeLength == 0 || messageTypeLength > kMaxMessageTypeBytes ||
      offset + messageTypeLength + 4 + 8 + 32 != length) {
    reject("AUTH_MESSAGE_TYPE_INVALID");
    return false;
  }
  memcpy(messageType_, frame + offset, messageTypeLength);
  messageType_[messageTypeLength] = '\0';
  offset += messageTypeLength;
  expectedLength_ = readU32(frame + offset);
  offset += 4;
  grantVersion_ = readU64(frame + offset);
  offset += 8;
  memcpy(expectedSha256_, frame + offset, sizeof(expectedSha256_));
  if (expectedLength_ == 0 || expectedLength_ > kMaxSignedPayloadBytes) {
    reject("AUTH_LENGTH_INVALID");
    return false;
  }
  packageLength_ = 0;
  expectedSequence_ = 0;
  active_ = true;
  return true;
}

bool AuthorizationTransferManager::handleChunk(const uint8_t* frame, size_t length) {
  // version, type, sequence, offset, chunk_len, bytes
  if (!active_ || length < 1 + 1 + 4 + 4 + 2) {
    reject("AUTH_NO_BEGIN");
    return false;
  }
  const uint32_t sequence = readU32(frame + 2);
  const uint32_t offset = readU32(frame + 6);
  const uint16_t chunkLength = static_cast<uint16_t>(frame[10] << 8 | frame[11]);
  if (length != static_cast<size_t>(12) + chunkLength ||
      sequence != expectedSequence_ || offset != packageLength_ ||
      packageLength_ + chunkLength > expectedLength_) {
    reject("AUTH_CHUNK_INVALID");
    return false;
  }
  memcpy(package_ + packageLength_, frame + 12, chunkLength);
  packageLength_ += chunkLength;
  ++expectedSequence_;
  return true;
}

bool AuthorizationTransferManager::handleCommit(const uint8_t* frame, size_t length) {
  if (!active_ || length != 2 + 4 + 32) {
    reject("AUTH_COMMIT_INVALID");
    return false;
  }
  const uint32_t totalLength = readU32(frame + 2);
  if (totalLength != expectedLength_ || packageLength_ != expectedLength_ ||
      memcmp(frame + 6, expectedSha256_, sizeof(expectedSha256_)) != 0) {
    reject("AUTH_COMMIT_MISMATCH");
    return false;
  }
  uint8_t digest[32]{};
  if (mbedtls_sha256_ret(package_, packageLength_, digest, 0) != 0 ||
      memcmp(digest, expectedSha256_, sizeof(digest)) != 0) {
    reject("AUTH_PAYLOAD_HASH_INVALID");
    return false;
  }
  // The verifier is the next boundary. Never treat a complete transfer as an
  // authorization success before COSE verification and NVS read-back exist.
  AuthorizationTransferResult result{};
  result.accepted = false;
  result.persisted = false;
  result.reasonCode = "AUTH_VERIFIER_UNAVAILABLE";
  result.grantVersion = grantVersion_;
  sendResult(result);
  reset();
  return false;
}

void AuthorizationTransferManager::onAuthorizationFrame(const uint8_t* payload,
                                                         size_t length,
                                                         uint32_t sessionId,
                                                         uint16_t connectionId,
                                                         bool connectionIdKnown) {
  if (!payload || length < 2 || length > 240) {
    reject("AUTH_FRAME_INVALID");
    return;
  }
  if (active_ && (sessionId != sessionId_ ||
      (connectionIdKnown && connectionIdKnown_ && connectionId != connectionId_))) {
    reject("AUTH_SESSION_CHANGED");
    return;
  }
  if (!active_) {
    sessionId_ = sessionId;
    connectionId_ = connectionId;
    connectionIdKnown_ = connectionIdKnown;
  }
  if (payload[0] != kProtocolVersion) {
    reject("AUTH_VERSION_UNSUPPORTED");
    return;
  }
  switch (static_cast<AuthorizationFrameType>(payload[1])) {
    case AuthorizationFrameType::BEGIN:
      if (active_) reject("AUTH_BEGIN_DUPLICATE");
      else handleBegin(payload, length);
      break;
    case AuthorizationFrameType::CHUNK:
      handleChunk(payload, length);
      break;
    case AuthorizationFrameType::COMMIT:
      handleCommit(payload, length);
      break;
    default:
      reject("AUTH_FRAME_TYPE_UNSUPPORTED");
      break;
  }
}
