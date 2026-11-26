#include "auth/AuthorizationTransferManager.h"

#include <esp_system.h>
#include <mbedtls/sha256.h>
#include <string.h>

#include "core/VerboseSerial.h"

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

uint32_t operationIdHash(const char* value) {
  // FNV-1a is only an in-device correlation token; it is not a security key.
  uint32_t hash = 2166136261u;
  for (size_t i = 0; value && value[i] != '\0'; ++i) {
    hash ^= static_cast<uint8_t>(value[i]);
    hash *= 16777619u;
  }
  return hash;
}

const char* purposeName(AuthorizationPurpose purpose) {
  switch (purpose) {
    case AuthorizationPurpose::INITIAL_AUTH: return "INITIAL_AUTH";
    case AuthorizationPurpose::AUTH_UPDATE: return "AUTH_UPDATE";
    case AuthorizationPurpose::QUOTA_TOPUP: return "QUOTA_TOPUP";
    case AuthorizationPurpose::ONLINE_CHECK: return "ONLINE_CHECK";
  }
  return "UNKNOWN";
}

const char* entitlementName(AuthorizationEntitlement entitlement) {
  switch (entitlement) {
    case AuthorizationEntitlement::ACTIVE: return "ACTIVE";
    case AuthorizationEntitlement::LOCKED: return "LOCKED";
    case AuthorizationEntitlement::PAID_OFF: return "PAID_OFF";
    case AuthorizationEntitlement::REVOKED: return "REVOKED";
  }
  return "UNKNOWN";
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
  transferStartedAtMs_ = 0;
  lastFrameAtMs_ = 0;
  lastChallengeAttemptAtMs_ = 0;
  memset(expectedSha256_, 0, sizeof(expectedSha256_));
  memset(operationId_, 0, sizeof(operationId_));
  memset(messageType_, 0, sizeof(messageType_));
}

void AuthorizationTransferManager::onAuthorizationSessionStarted(
    uint32_t sessionId, uint16_t connectionId, bool connectionIdKnown) {
  (void)connectionId;
  (void)connectionIdKnown;
  reset();
  onlineCheckReplay_.clear();
  sessionId_ = sessionId;
  connectionId_ = connectionId;
  connectionIdKnown_ = connectionIdKnown;
  challengeSessionId_ = sessionId;
  if (authorizationService_) authorizationService_->beginConnectionVerification();
  issueChallenge();
}

void AuthorizationTransferManager::issueChallenge() {
  uint8_t challenge[AuthorizationChallengeFrameCodec::kChallengeBytes]{};
  esp_fill_random(challenge, sizeof(challenge));
  pendingChallenge_.begin(challenge, sizeof(challenge), sessionId_);
  challengeSent_ = false;
  lastChallengeAttemptAtMs_ = 0;
  if (!sendChallenge()) {
    // Keep the challenge pending. A later auth frame can still be rejected
    // with a stable reason, and the next BLE session gets a fresh challenge.
    SW_VERBOSE_SERIAL_PRINTLN("[AUTH] event=challenge_notify_failed");
  }
}

bool AuthorizationTransferManager::sendChallenge() {
  if (!responsePort_ || !pendingChallenge_.pending()) return false;
  uint8_t frame[64]{};
  const size_t length = AuthorizationChallengeFrameCodec::encode(
      pendingChallenge_.bytes(), AuthorizationPendingChallenge::kBytes, challengeSessionId_,
      frame, sizeof(frame));
  if (length == 0) return false;
  const bool sent = responsePort_->sendAuthorizationResponse(frame, length);
  if (sent) challengeSent_ = true;
  return sent;
}

bool AuthorizationTransferManager::consumePendingChallenge(
    const AuthorizationVerifiedMessage& message) {
  return pendingChallenge_.consume(message.requestNonce, message.requestNonceLength, sessionId_);
}

void AuthorizationTransferManager::reject(const char* reasonCode) {
  const uint32_t sessionId = sessionId_;
  const uint16_t connectionId = connectionId_;
  const bool connectionIdKnown = connectionIdKnown_;
  AuthorizationTransferResult result{};
  result.accepted = false;
  result.applied = false;
  result.persisted = false;
  result.reasonCode = reasonCode;
  result.actualState = authorizationService_
      ? entitlementName(authorizationService_->snapshot().entitlement)
      : "UNKNOWN";
  result.grantVersion = grantVersion_;
  if (authorizationService_) {
    result.usedSessionCount = authorizationService_->usage().usedSessionCount;
    result.usedRuntimeSec = authorizationService_->usage().usedRuntimeSec;
  }
  sendResult(result);
  reset();
  // Keep the BLE session usable for an explicit retry. A rejected transfer
  // must not leave the APP holding a challenge whose session binding was
  // cleared; issue a fresh challenge after the NACK and before the next BEGIN.
  if (sessionId != 0) {
    sessionId_ = sessionId;
    connectionId_ = connectionId;
    connectionIdKnown_ = connectionIdKnown;
    challengeSessionId_ = sessionId;
    issueChallenge();
  }
}

bool AuthorizationTransferManager::sendResult(const AuthorizationTransferResult& result) {
  if (!responsePort_) return false;
  uint8_t frame[224]{};
  const size_t frameLength = AuthorizationAckFrameCodec::encode(
      operationId_, result, frame, sizeof(frame));
  return frameLength > 0 && responsePort_->sendAuthorizationResponse(frame, frameLength);
}

bool AuthorizationTransferManager::sendReplayedOnlineCheck(const uint8_t payloadDigest[32]) {
  if (!onlineCheckReplay_.matches(sessionId_, operationId_, payloadDigest)) return false;
  const AuthorizationTransferResult result = onlineCheckReplay_.result();
  return sendResult(result);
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
  transferStartedAtMs_ = millis();
  lastFrameAtMs_ = transferStartedAtMs_;
  active_ = true;
  // Re-notify once on BEGIN so a client that enabled notifications just
  // after BLE_CONNECTED still receives the session challenge.
  sendChallenge();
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
  if (!authorizationService_ || !authorizationService_->boardId() ||
      authorizationService_->boardId()[0] == '\0') {
    reject("AUTH_DEVICE_ID_UNAVAILABLE");
    return false;
  }
  AuthorizationVerifiedMessage verified{};
  const char* verifyReason = "AUTH_SIGNATURE_INVALID";
  if (!verifier_.verify(package_, packageLength_, authorizationService_->boardId(),
                        verified, verifyReason)) {
    reject(verifyReason);
    return false;
  }
  if (strcmp(messageType_, purposeName(verified.purpose)) != 0) {
    reject("AUTH_MESSAGE_TYPE_MISMATCH");
    return false;
  }
  // A lost ACK can cause the APP to retransmit the exact signed ONLINE_CHECK
  // package.  Return the original result before consuming the freshly issued
  // challenge.  A different operation or payload still has to prove the
  // current challenge below.
  const bool wasOnlineCheck = verified.purpose == AuthorizationPurpose::ONLINE_CHECK;
  if (wasOnlineCheck && sendReplayedOnlineCheck(digest)) {
    reset();
    return true;
  }
  if (wasOnlineCheck &&
      !consumePendingChallenge(verified)) {
    reject("AUTH_ONLINE_CHECK_CHALLENGE_INVALID");
    return false;
  }
  if (verified.purpose != AuthorizationPurpose::ONLINE_CHECK &&
      verified.snapshot.grantVersion != grantVersion_) {
    reject("AUTH_GRANT_VERSION_MISMATCH");
    return false;
  }
  const char* applyReason = "AUTH_APPLY_FAILED";
  if (!authorizationService_->applyVerifiedMessage(verified, applyReason)) {
    reject(applyReason);
    return false;
  }
  AuthorizationTransferResult result{};
  result.accepted = true;
  result.applied = true;
  result.persisted = true;
  result.reasonCode = "NONE";
  result.actualState = entitlementName(authorizationService_->snapshot().entitlement);
  result.grantVersion = authorizationService_->snapshot().grantVersion;
  result.usedSessionCount = authorizationService_->usage().usedSessionCount;
  result.usedRuntimeSec = authorizationService_->usage().usedRuntimeSec;
  sendResult(result);
  if (wasOnlineCheck) {
    onlineCheckReplay_.remember(sessionId_, operationId_, digest, result);
    issueChallenge();
  }
  reset();
  return true;
}

bool AuthorizationTransferManager::handleOfflineRequest(const uint8_t* frame, size_t length) {
  // version, type, state(OFFLINE=2), operation_id_len, operation_id
  if (length < 4) {
    reject("AUTH_OFFLINE_REQUEST_INVALID");
    return false;
  }
  const uint8_t state = frame[2];
  const uint8_t operationLength = frame[3];
  if (state != 2 || operationLength == 0 || operationLength > kMaxOperationIdBytes ||
      length != static_cast<size_t>(4) + operationLength) {
    reject("AUTH_OFFLINE_REQUEST_INVALID");
    return false;
  }
  memcpy(operationId_, frame + 4, operationLength);
  operationId_[operationLength] = '\0';
  grantVersion_ = authorizationService_ ? authorizationService_->snapshot().grantVersion : 0;
  const bool accepted = authorizationService_ &&
      authorizationService_->enterOffline(operationIdHash(operationId_));
  AuthorizationTransferResult result{};
  result.accepted = accepted;
  result.applied = accepted;
  result.persisted = false;
  result.reasonCode = accepted ? "NONE" : "AUTH_OFFLINE_NOT_ALLOWED";
  result.actualState = accepted ? "OFFLINE" :
      (authorizationService_ ? entitlementName(authorizationService_->snapshot().entitlement) : "UNKNOWN");
  result.grantVersion = grantVersion_;
  if (authorizationService_) {
    result.usedSessionCount = authorizationService_->usage().usedSessionCount;
    result.usedRuntimeSec = authorizationService_->usage().usedRuntimeSec;
  }
  sendResult(result);
  reset();
  return accepted;
}

void AuthorizationTransferManager::onAuthorizationFrame(const uint8_t* payload,
                                                         size_t length,
                                                         uint32_t sessionId,
                                                         uint16_t connectionId,
                                                         bool connectionIdKnown) {
  expireIfNeeded(millis());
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
  lastFrameAtMs_ = millis();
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
    case AuthorizationFrameType::OFFLINE_REQUEST:
      if (active_) reject("AUTH_OFFLINE_BUSY");
      else handleOfflineRequest(payload, length);
      break;
    default:
      reject("AUTH_FRAME_TYPE_UNSUPPORTED");
      break;
  }
}

void AuthorizationTransferManager::expireIfNeeded(uint32_t nowMs) {
  if (!active_) return;
  const bool idleExpired = nowMs - lastFrameAtMs_ > kTransferIdleTimeoutMs;
  const bool totalExpired = nowMs - transferStartedAtMs_ > kTransferMaxDurationMs;
  if (idleExpired || totalExpired) {
    reject(totalExpired ? "AUTH_TRANSFER_EXPIRED" : "AUTH_TRANSFER_TIMEOUT");
  }
}

void AuthorizationTransferManager::onAuthorizationTick(uint32_t nowMs) {
  expireIfNeeded(nowMs);
  // The first challenge can be emitted before the asynchronous MTU
  // negotiation completes. Keep it pending and retry at a bounded rate after
  // the negotiated notification capacity becomes available.
  if (pendingChallenge_.pending() && !challengeSent_ &&
      (lastChallengeAttemptAtMs_ == 0 || nowMs - lastChallengeAttemptAtMs_ >= 250)) {
    lastChallengeAttemptAtMs_ = nowMs;
    sendChallenge();
  }
}
