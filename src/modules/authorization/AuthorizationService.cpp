#include "AuthorizationService.h"

#include <mbedtls/sha256.h>
#include <string.h>

#include "core/VerboseSerial.h"

namespace {

char hexDigit(uint8_t value) {
  return value < 10 ? static_cast<char>('0' + value)
                   : static_cast<char>('a' + value - 10);
}

int hexValue(char value) {
  if (value >= '0' && value <= '9') return value - '0';
  if (value >= 'a' && value <= 'f') return value - 'a' + 10;
  if (value >= 'A' && value <= 'F') return value - 'A' + 10;
  return -1;
}

}  // namespace

bool AuthorizationService::begin(const String& deviceId) {
  boundDeviceId = deviceId;
  current = AuthorizationStatus{};
  current.deviceId = deviceId;
  resetTransfer();
  const bool loaded = loadStored();
  if (!loaded) {
    current.state = AuthorizationState::UNPROVISIONED;
    current.grantVersion = 0;
    current.contractMode = "";
    current.environment = "";
  }
  return loaded;
}

bool AuthorizationService::loadStored() {
  if (!preferences.begin("device_auth", false)) return false;
  const uint8_t active = preferences.getUChar("active", 0);
  const String record = preferences.getString(active == 0 ? "slot0" : "slot1", "");
  preferences.end();
  if (record.length() == 0) return false;

  int first = record.indexOf('|');
  int second = first < 0 ? -1 : record.indexOf('|', first + 1);
  int third = second < 0 ? -1 : record.indexOf('|', second + 1);
  if (first <= 0 || second <= first || third <= second) return false;
  const String deviceId = record.substring(0, first);
  if (deviceId != boundDeviceId) return false;
  current.deviceId = deviceId;
  current.grantVersion = static_cast<uint32_t>(record.substring(first + 1, second).toInt());
  current.contractMode = record.substring(second + 1, third);
  current.environment = record.substring(third + 1);
  current.state = current.grantVersion > 0
      ? AuthorizationState::AUTHORIZED : AuthorizationState::INVALID;
  return current.state == AuthorizationState::AUTHORIZED;
}

bool AuthorizationService::persist(const AuthorizationStatus& next) {
  if (!preferences.begin("device_auth", false)) return false;
  const uint8_t active = preferences.getUChar("active", 0);
  const uint8_t target = active == 0 ? 1 : 0;
  String record;
  record.reserve(128);
  record = next.deviceId;
  record += '|';
  record += next.grantVersion;
  record += '|';
  record += next.contractMode;
  record += '|';
  record += next.environment;
  const size_t written = preferences.putString(target == 0 ? "slot0" : "slot1", record);
  const bool markerWritten = written == record.length() && preferences.putUChar("active", target) == 1;
  preferences.end();
  return markerWritten;
}

bool AuthorizationService::decodeHex(const String& hex, String& outBytes) const {
  if (hex.length() == 0 || (hex.length() % 2) != 0 || hex.length() > kMaxGrantBytes * 2) {
    return false;
  }
  outBytes.reserve(hex.length() / 2);
  outBytes = "";
  for (size_t index = 0; index < hex.length(); index += 2) {
    const int high = hexValue(hex[index]);
    const int low = hexValue(hex[index + 1]);
    if (high < 0 || low < 0) return false;
    outBytes += static_cast<char>((high << 4) | low);
  }
  return true;
}

bool AuthorizationService::sha256Hex(const String& value, String& outHex) const {
  uint8_t digest[32]{};
  if (mbedtls_sha256_ret(
          reinterpret_cast<const unsigned char*>(value.c_str()), value.length(), digest, 0) != 0) {
    return false;
  }
  outHex = "";
  outHex.reserve(64);
  for (uint8_t byte : digest) {
    outHex += hexDigit(static_cast<uint8_t>(byte >> 4));
    outHex += hexDigit(static_cast<uint8_t>(byte & 0x0f));
  }
  return true;
}

bool AuthorizationService::readField(const String& payload, const char* key, String& out) const {
  const String prefix = String(key) + "=";
  const int start = payload.indexOf(prefix);
  if (start < 0) return false;
  const int valueStart = start + prefix.length();
  int end = payload.indexOf(';', valueStart);
  if (end < 0) end = payload.length();
  out = payload.substring(valueStart, end);
  out.trim();
  return out.length() > 0;
}

bool AuthorizationService::parseGrant(const String& payload, AuthorizationStatus& out) const {
  String schema;
  String version;
  String deviceId;
  String contractMode;
  String environment;
  String signature;
  if (!readField(payload, "schema_version", schema) || schema != "1" ||
      !readField(payload, "grant_version", version) ||
      !readField(payload, "device_id", deviceId) ||
      !readField(payload, "contract_mode", contractMode) ||
      !readField(payload, "environment", environment) ||
      !readField(payload, "signature", signature)) {
    return false;
  }
  if (deviceId != boundDeviceId || (contractMode != "FULL_PAID" && contractMode != "INSTALLMENT")) {
    return false;
  }
#if defined(SW_AUTH_TEST_MODE)
  if (environment != "test" || signature != "test-signature") return false;
#else
  return false;
#endif
  const uint32_t grantVersion = static_cast<uint32_t>(version.toInt());
  if (grantVersion == 0) return false;
  out.state = AuthorizationState::AUTHORIZED;
  out.grantVersion = grantVersion;
  out.deviceId = deviceId;
  out.contractMode = contractMode;
  out.environment = environment;
  return true;
}

void AuthorizationService::resetTransfer() {
  transferOpen = false;
  transferId = "";
  transferHex = "";
  transferTotalBytes = 0;
  transferGrantVersion = 0;
  transferNextChunkIndex = 0;
  transferSha256 = "";
}

bool AuthorizationService::handleBegin(const AuthorizationTransferCommand& command, String& outAck) {
  if (command.transferId.length() == 0 || command.transferId.length() > 64 ||
      command.totalBytes == 0 || command.totalBytes > kMaxGrantBytes ||
      command.grantVersion == 0 || command.sha256.length() != 64) {
    outAck = "NACK:AUTH reason=参数无效（INVALID_PARAM）";
    return false;
  }
  resetTransfer();
  transferOpen = true;
  transferId = command.transferId;
  transferTotalBytes = command.totalBytes;
  transferGrantVersion = command.grantVersion;
  transferNextChunkIndex = 0;
  transferSha256 = command.sha256;
  transferHex.reserve(command.totalBytes * 2);
  outAck = "ACK:AUTH_BEGIN transfer_id=";
  outAck += transferId;
  return true;
}

bool AuthorizationService::handleChunk(const AuthorizationTransferCommand& command, String& outAck) {
  if (!transferOpen || command.transferId != transferId ||
      command.chunkIndex != transferNextChunkIndex ||
      command.dataHex.length() == 0 || command.dataHex.length() > kMaxChunkHexChars ||
      (command.dataHex.length() % 2) != 0 || transferHex.length() + command.dataHex.length() > kMaxGrantBytes * 2) {
    outAck = "NACK:AUTH reason=分片顺序或内容无效（CHUNK_INVALID）";
    return false;
  }
  String ignored;
  if (!decodeHex(command.dataHex, ignored)) {
    outAck = "NACK:AUTH reason=分片编码无效（CHUNK_ENCODING_INVALID）";
    return false;
  }
  transferHex += command.dataHex;
  ++transferNextChunkIndex;
  outAck = "ACK:AUTH_CHUNK transfer_id=";
  outAck += transferId;
  outAck += " index=";
  outAck += command.chunkIndex;
  return true;
}

bool AuthorizationService::handleCommit(const AuthorizationTransferCommand& command, String& outAck) {
  if (!transferOpen || command.transferId != transferId || transferHex.length() / 2 != transferTotalBytes) {
    outAck = "NACK:AUTH reason=授权传输未完成（TRANSFER_INCOMPLETE）";
    return false;
  }
  String payload;
  String digest;
  if (!decodeHex(transferHex, payload) || !sha256Hex(payload, digest) ||
      !digest.equalsIgnoreCase(transferSha256)) {
    resetTransfer();
    outAck = "NACK:AUTH reason=授权完整性校验失败（INTEGRITY_FAILED）";
    return false;
  }
  AuthorizationStatus next;
  if (!parseGrant(payload, next) || next.grantVersion != transferGrantVersion ||
      (current.state == AuthorizationState::AUTHORIZED && next.grantVersion < current.grantVersion) ||
      !persist(next)) {
    resetTransfer();
    outAck = "NACK:AUTH reason=授权校验或保存失败（GRANT_REJECTED）";
    return false;
  }
  current = next;
  resetTransfer();
  outAck = statusAck();
  SW_VERBOSE_SERIAL_PRINTF(
      "[AUTH] result=authorized grant_version=%lu mode=%s device_suffix=%s\n",
      static_cast<unsigned long>(current.grantVersion),
      current.contractMode.c_str(),
      current.deviceId.length() > 8 ? current.deviceId.substring(current.deviceId.length() - 8).c_str() : "invalid");
  return true;
}

String AuthorizationService::statusAck() const {
  String out = "ACK:AUTH_STATUS state=";
  out += authorizationStateName(current.state);
  out += " grant_version=";
  out += current.grantVersion;
  out += " contract_mode=";
  out += current.contractMode;
  out += " environment=";
  out += current.environment;
  return out;
}

bool AuthorizationService::canStart() const {
#if defined(SW_AUTH_TEST_MODE)
  return current.state == AuthorizationState::AUTHORIZED;
#else
  return true;
#endif
}
