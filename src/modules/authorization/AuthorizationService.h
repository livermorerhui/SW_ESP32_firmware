#pragma once

#include <Arduino.h>
#include <Preferences.h>

#include "core/CommandBus.h"

enum class AuthorizationState : uint8_t {
  UNPROVISIONED,
  AUTHORIZED,
  INVALID,
};

inline const char* authorizationStateName(AuthorizationState state) {
  switch (state) {
    case AuthorizationState::UNPROVISIONED: return "UNPROVISIONED";
    case AuthorizationState::AUTHORIZED: return "AUTHORIZED";
    case AuthorizationState::INVALID: return "INVALID";
  }
  return "UNKNOWN";
}

struct AuthorizationStatus {
  AuthorizationState state = AuthorizationState::UNPROVISIONED;
  uint32_t grantVersion = 0;
  String contractMode;
  String deviceId;
  String environment;
};

// 授权模块只负责授权协议、校验、持久化和状态查询。
// 设备身份真相来自 FirmwareDeviceIdentityProvider；启动动作仍由
// SystemStateMachine 负责。生产签名算法和密钥不在测试实现中落地。
class AuthorizationService {
public:
  static constexpr size_t kMaxGrantBytes = 4096;
  static constexpr size_t kMaxChunkHexChars = 320;

  bool begin(const String& deviceId);
  bool handleBegin(const AuthorizationTransferCommand& command, String& outAck);
  bool handleChunk(const AuthorizationTransferCommand& command, String& outAck);
  bool handleCommit(const AuthorizationTransferCommand& command, String& outAck);
  String statusAck() const;
  AuthorizationStatus status() const { return current; }
  bool canStart() const;

private:
  bool loadStored();
  bool persist(const AuthorizationStatus& next);
  bool decodeHex(const String& hex, String& outBytes) const;
  bool sha256Hex(const String& value, String& outHex) const;
  bool readField(const String& payload, const char* key, String& out) const;
  bool parseGrant(const String& payload, AuthorizationStatus& out) const;
  void resetTransfer();

  String boundDeviceId;
  AuthorizationStatus current;
  Preferences preferences;
  bool transferOpen = false;
  String transferId;
  String transferHex;
  uint32_t transferTotalBytes = 0;
  uint32_t transferGrantVersion = 0;
  uint32_t transferNextChunkIndex = 0;
  String transferSha256;
};
