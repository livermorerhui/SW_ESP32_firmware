#include <Arduino.h>

#include "AuthVectorSmokeData.h"
#include "../../../src/auth/AuthorizationVerifier.cpp"

namespace {
constexpr const char* kExpectedBoardId = "sw1_0123456789abcdef0123456789abcdef";
}

void setup() {
  Serial.begin(115200);
  delay(200);
  AuthorizationVerifier verifier;
  size_t passed = 0;
  for (size_t index = 0; index < kAuthVectorCaseCount; ++index) {
    const AuthVectorSmokeCase& test = kAuthVectorCases[index];
    AuthorizationVerifiedMessage message{};
    const char* reason = nullptr;
    const bool verified = verifier.verify(
        test.bytes, test.length, kExpectedBoardId, message, reason);
    const bool ok = verified == test.expected;
    if (ok) ++passed;
    Serial.printf(
        "[AUTH_VECTOR] name=%s expected=%d verified=%d result=%s reason=%s\n",
        test.name, test.expected ? 1 : 0, verified ? 1 : 0,
        ok ? "PASS" : "FAIL", reason ? reason : "NONE");
  }
  Serial.printf("[AUTH_VECTOR] passed=%u total=%u\n",
                static_cast<unsigned>(passed),
                static_cast<unsigned>(kAuthVectorCaseCount));
}

void loop() {
  delay(1000);
}
