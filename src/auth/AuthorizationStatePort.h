#pragma once

// Narrow read-only boundary consumed by SystemStateMachine. The authorization
// module reports only whether a new session may start and why it was rejected.
// It never owns Wave/I2S or safety actions.
class AuthorizationStatePort {
public:
  virtual bool startupAllowed() const = 0;
  virtual bool authorizationRequired() const = 0;
  virtual const char* authorizationReasonCode() const = 0;
  virtual ~AuthorizationStatePort() = default;
};
