#pragma once

#include <stdint.h>

// The APP owns the network observation. The firmware only receives the
// resulting state transition through this narrow port. An unsigned OFFLINE
// transition may reduce available service, but ONLINE is applied only by the
// verified ONLINE_CHECK path in AuthorizationService.
enum class AuthorizationConnectionState : uint8_t {
  UNKNOWN = 0,
  ONLINE = 1,
  OFFLINE = 2,
};

class AuthorizationConnectionStatePort {
public:
  virtual bool enterOffline(uint32_t operationIdHash) = 0;
  virtual AuthorizationConnectionState connectionState() const = 0;
  virtual ~AuthorizationConnectionStatePort() = default;
};
