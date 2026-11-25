#pragma once

#include <stddef.h>
#include <stdint.h>

#include "auth/AuthorizationTypes.h"

struct AuthorizationVerifiedMessage {
  AuthorizationPurpose purpose = AuthorizationPurpose::INITIAL_AUTH;
  // The signed grant version is present for every purpose, including
  // ONLINE_CHECK where the rest of the authorization snapshot is omitted.
  uint64_t grantVersion = 0;
  AuthorizationSnapshot snapshot{};
  // QUOTA_TOPUP and ONLINE_CHECK intentionally omit field 20. The service
  // must not mistake the default false value for a signed FULL_PAID grant.
  bool authorizationRequiredPresent = false;
  uint8_t requestNonce[32]{};
  size_t requestNonceLength = 0;
  uint64_t serverTimeUtc = 0;
  uint64_t responseExpiresAt = 0;
  char responseId[48]{};
};

class AuthorizationVerifier final {
public:
  bool verify(const uint8_t* coseSign1,
              size_t length,
              const char* expectedBoardId,
              AuthorizationVerifiedMessage& out,
              const char*& reasonCode) const;

private:
  bool verifySignature(const uint8_t* coseSign1,
                       size_t length,
                       uint8_t* payload,
                       size_t& payloadLength,
                       const char*& reasonCode) const;
  bool parsePayload(const uint8_t* payload,
                    size_t length,
                    const char* expectedBoardId,
                    AuthorizationVerifiedMessage& out,
                    const char*& reasonCode) const;
};
