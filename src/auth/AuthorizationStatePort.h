#pragma once

// Narrow read-only boundary consumed by SystemStateMachine. The authorization
// module reports only whether a new session may start and why it was rejected.
// It never owns Wave/I2S or safety actions.
class AuthorizationStatePort {
public:
  virtual bool startupAllowed() const = 0;
  // Runtime permission is checked while output is already running. It is
  // separate from startupAllowed so an exhausted quota can trigger a
  // controlled stop without being represented as a safety fault.
  virtual bool runtimeAllowed() const = 0;
  virtual bool authorizationRequired() const = 0;
  virtual const char* authorizationReasonCode() const = 0;
  virtual const char* runtimeReasonCode() const = 0;
  virtual ~AuthorizationStatePort() = default;
};
