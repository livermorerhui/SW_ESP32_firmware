#include "auth/AuthorizationVerifier.h"

#include <cbor.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>
#include <string.h>

namespace {
constexpr size_t kMaxPayloadBytes = 1536;
constexpr size_t kMaxProtectedBytes = 128;
constexpr size_t kMaxSignatureBytes = 64;
constexpr uint64_t kCoseSign1Tag = 18;
constexpr int64_t kCoseAlgEs256 = -7;
constexpr uint64_t kMaxUint32 = 0xffffffffULL;

// TEST trust anchor only. Production builds must inject a separate public key
// and key id; they must never inherit this test key.
#if defined(SW_AUTH_TEST_KEY)
constexpr uint8_t kTestPublicKeyDer[] = {
    0x30, 0x59, 0x30, 0x13, 0x06, 0x07, 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x02,
    0x01, 0x06, 0x08, 0x2a, 0x86, 0x48, 0xce, 0x3d, 0x03, 0x01, 0x07, 0x03,
    0x42, 0x00, 0x04, 0x74, 0x5d, 0xdd, 0x5b, 0x70, 0x56, 0xae, 0x66, 0xaf,
    0x3a, 0x78, 0x0b, 0x09, 0xf6, 0x6a, 0x16, 0x9c, 0xaa, 0xed, 0x69, 0xa4,
    0x5a, 0x36, 0x85, 0x0f, 0x44, 0x32, 0xc1, 0x99, 0x67, 0xb7, 0xb2, 0xf1,
    0x2f, 0xf0, 0xcd, 0x14, 0xb8, 0x0b, 0x88, 0x83, 0x88, 0xf8, 0x6f, 0x91,
    0xb8, 0x4d, 0x04, 0x3e, 0x58, 0x96, 0xab, 0xcc, 0x16, 0x1b, 0x07, 0x28,
    0x87, 0xb9, 0x4c, 0xf3, 0xc5, 0xfa, 0x09,
};
constexpr char kTestKeyId[] = "sw-auth-test-v1";
#endif

bool getUint(const CborValue& value, uint64_t& out) {
  if (!cbor_value_is_unsigned_integer(&value)) return false;
  return cbor_value_get_uint64(&value, &out) == CborNoError;
}

bool copyText(const CborValue& value, char* out, size_t capacity) {
  if (!cbor_value_is_text_string(&value)) return false;
  size_t length = 0;
  if (cbor_value_get_string_length(&value, &length) != CborNoError ||
      length >= capacity) return false;
  CborValue next;
  size_t copied = length + 1;
  if (cbor_value_copy_text_string(&value, out, &copied, &next) != CborNoError) return false;
  out[length] = '\0';
  return true;
}

bool copyBytes(const CborValue& value, uint8_t* out, size_t capacity, size_t& length) {
  if (!cbor_value_is_byte_string(&value)) return false;
  if (cbor_value_get_string_length(&value, &length) != CborNoError || length > capacity) {
    return false;
  }
  CborValue next;
  size_t copied = length;
  return cbor_value_copy_byte_string(&value, out, &copied, &next) == CborNoError && copied == length;
}

bool readMapKey(const CborValue& value, int64_t& out) {
  if (!cbor_value_is_integer(&value)) return false;
  return cbor_value_get_int64(&value, &out) == CborNoError;
}

bool rawSignatureToDer(const uint8_t raw[64], uint8_t der[80], size_t& derLength) {
  size_t r = 0;
  while (r < 32 && raw[r] == 0) ++r;
  size_t s = 32;
  while (s < 64 && raw[s] == 0) ++s;
  const size_t rLength = 32 - r + ((r < 32 && (raw[r] & 0x80u)) ? 1 : 0);
  const size_t sLength = 64 - s + ((s < 64 && (raw[s] & 0x80u)) ? 1 : 0);
  const size_t sequenceLength = 2 + rLength + 2 + sLength;
  if (sequenceLength > 77) return false;
  size_t offset = 0;
  der[offset++] = 0x30;
  der[offset++] = static_cast<uint8_t>(sequenceLength);
  der[offset++] = 0x02;
  der[offset++] = static_cast<uint8_t>(rLength);
  if (rLength > 32 - r) der[offset++] = 0;
  if (r < 32) {
    memcpy(der + offset, raw + r, 32 - r);
    offset += 32 - r;
  }
  der[offset++] = 0x02;
  der[offset++] = static_cast<uint8_t>(sLength);
  if (sLength > 64 - s) der[offset++] = 0;
  if (s < 64) {
    memcpy(der + offset, raw + s, 64 - s);
    offset += 64 - s;
  }
  derLength = offset;
  return true;
}
}

bool AuthorizationVerifier::verify(const uint8_t* coseSign1,
                                   size_t length,
                                   const char* expectedBoardId,
                                   AuthorizationVerifiedMessage& out,
                                   const char*& reasonCode) const {
  reasonCode = "AUTH_SIGNATURE_INVALID";
  uint8_t payload[kMaxPayloadBytes]{};
  size_t payloadLength = 0;
  if (!verifySignature(coseSign1, length, payload, payloadLength, reasonCode)) return false;
  return parsePayload(payload, payloadLength, expectedBoardId, out, reasonCode);
}

bool AuthorizationVerifier::verifySignature(const uint8_t* coseSign1,
                                            size_t length,
                                            uint8_t* payload,
                                            size_t& payloadLength,
                                            const char*& reasonCode) const {
#if !defined(SW_AUTH_TEST_KEY)
  (void)coseSign1;
  (void)length;
  (void)payload;
  (void)payloadLength;
  reasonCode = "AUTH_TRUST_ANCHOR_UNAVAILABLE";
  return false;
#else
  if (!coseSign1 || length == 0 || length > 2048 || !payload) {
    reasonCode = "AUTH_COSE_INVALID";
    return false;
  }
  CborParser parser;
  CborValue root;
  if (cbor_parser_init(coseSign1, length, CborValidateBasic, &parser, &root) != CborNoError ||
      !cbor_value_is_tag(&root)) {
    reasonCode = "AUTH_COSE_INVALID";
    return false;
  }
  CborTag tag = 0;
  if (cbor_value_get_tag(&root, &tag) != CborNoError || tag != kCoseSign1Tag ||
      cbor_value_skip_tag(&root) != CborNoError || !cbor_value_is_array(&root)) {
    reasonCode = "AUTH_COSE_SHAPE_INVALID";
    return false;
  }
  size_t arrayLength = 0;
  if (cbor_value_get_array_length(&root, &arrayLength) != CborNoError || arrayLength != 4) {
    reasonCode = "AUTH_COSE_SHAPE_INVALID";
    return false;
  }
  CborValue array;
  if (cbor_value_enter_container(&root, &array) != CborNoError) {
    reasonCode = "AUTH_COSE_SHAPE_INVALID";
    return false;
  }
  uint8_t protectedHeaders[kMaxProtectedBytes]{};
  size_t protectedLength = 0;
  CborValue next;
  if (cbor_value_copy_byte_string(&array, protectedHeaders, &protectedLength, &next) != CborNoError) {
    reasonCode = "AUTH_PROTECTED_HEADER_INVALID";
    return false;
  }
  array = next;
  if (!cbor_value_is_map(&array)) {
    reasonCode = "AUTH_UNPROTECTED_HEADER_INVALID";
    return false;
  }
  size_t unprotectedLength = 0;
  if (cbor_value_get_map_length(&array, &unprotectedLength) != CborNoError || unprotectedLength != 0) {
    reasonCode = "AUTH_UNPROTECTED_HEADER_INVALID";
    return false;
  }
  if (cbor_value_advance(&array) != CborNoError) return false;
  if (!copyBytes(array, payload, kMaxPayloadBytes, payloadLength)) {
    reasonCode = "AUTH_PAYLOAD_INVALID";
    return false;
  }
  if (cbor_value_advance(&array) != CborNoError) return false;
  uint8_t rawSignature[kMaxSignatureBytes]{};
  size_t signatureLength = 0;
  if (!copyBytes(array, rawSignature, sizeof(rawSignature), signatureLength) || signatureLength != 64) {
    reasonCode = "AUTH_SIGNATURE_INVALID";
    return false;
  }
  if (cbor_value_leave_container(&root, &array) != CborNoError) return false;

  CborParser headerParser;
  CborValue headerRoot;
  if (cbor_parser_init(protectedHeaders, protectedLength, CborValidateBasic,
                       &headerParser, &headerRoot) != CborNoError ||
      !cbor_value_is_map(&headerRoot)) {
    reasonCode = "AUTH_PROTECTED_HEADER_INVALID";
    return false;
  }
  CborValue headerMap;
  if (cbor_value_enter_container(&headerRoot, &headerMap) != CborNoError) return false;
  bool algOk = false;
  bool contentTypeOk = false;
  bool keyIdOk = false;
  while (!cbor_value_at_end(&headerMap)) {
    int64_t key = 0;
    if (!readMapKey(headerMap, key) || cbor_value_advance(&headerMap) != CborNoError) return false;
    if (key == 1) {
      int64_t algorithm = 0;
      algOk = cbor_value_is_integer(&headerMap) &&
          cbor_value_get_int64(&headerMap, &algorithm) == CborNoError &&
          algorithm == kCoseAlgEs256;
    } else if (key == 3) {
      bool equal = false;
      contentTypeOk = cbor_value_text_string_equals(&headerMap, "application/sw-auth+cbor", &equal) == CborNoError && equal;
    } else if (key == 4) {
      uint8_t keyId[32]{};
      size_t keyIdLength = 0;
      keyIdOk = copyBytes(headerMap, keyId, sizeof(keyId), keyIdLength) &&
          keyIdLength == strlen(kTestKeyId) && memcmp(keyId, kTestKeyId, keyIdLength) == 0;
    }
    if (cbor_value_advance(&headerMap) != CborNoError) return false;
  }
  if (!algOk || !contentTypeOk || !keyIdOk) {
    reasonCode = "AUTH_PROTECTED_HEADER_INVALID";
    return false;
  }

  uint8_t sigStructure[1900]{};
  CborEncoder encoder;
  CborEncoder arrayEncoder;
  cbor_encoder_init(&encoder, sigStructure, sizeof(sigStructure), 0);
  if (cbor_encoder_create_array(&encoder, &arrayEncoder, 4) != CborNoError ||
      cbor_encode_text_stringz(&arrayEncoder, "Signature1") != CborNoError ||
      cbor_encode_byte_string(&arrayEncoder, protectedHeaders, protectedLength) != CborNoError ||
      cbor_encode_byte_string(&arrayEncoder, nullptr, 0) != CborNoError ||
      cbor_encode_byte_string(&arrayEncoder, payload, payloadLength) != CborNoError ||
      cbor_encoder_close_container_checked(&encoder, &arrayEncoder) != CborNoError) {
    reasonCode = "AUTH_SIGNATURE_INVALID";
    return false;
  }
  const size_t sigStructureLength = cbor_encoder_get_buffer_size(&encoder, sigStructure);
  uint8_t digest[32]{};
  if (mbedtls_sha256_ret(sigStructure, sigStructureLength, digest, 0) != 0) return false;
  uint8_t derSignature[80]{};
  size_t derLength = 0;
  if (!rawSignatureToDer(rawSignature, derSignature, derLength)) return false;
  mbedtls_pk_context publicKey;
  mbedtls_pk_init(&publicKey);
  const int parseResult = mbedtls_pk_parse_public_key(
      &publicKey, kTestPublicKeyDer, sizeof(kTestPublicKeyDer));
  const int verifyResult = parseResult == 0
      ? mbedtls_pk_verify(&publicKey, MBEDTLS_MD_SHA256, digest, sizeof(digest), derSignature, derLength)
      : -1;
  mbedtls_pk_free(&publicKey);
  if (verifyResult != 0) {
    reasonCode = "AUTH_SIGNATURE_INVALID";
    return false;
  }
  return true;
#endif
}

bool AuthorizationVerifier::parsePayload(const uint8_t* payload,
                                         size_t length,
                                         const char* expectedBoardId,
                                         AuthorizationVerifiedMessage& out,
                                         const char*& reasonCode) const {
  out = AuthorizationVerifiedMessage{};
  CborParser parser;
  CborValue root;
  if (!payload || length == 0 || cbor_parser_init(payload, length, CborValidateBasic, &parser, &root) != CborNoError ||
      !cbor_value_is_map(&root)) {
    reasonCode = "AUTH_PAYLOAD_INVALID";
    return false;
  }
  CborValue map;
  if (cbor_value_enter_container(&root, &map) != CborNoError) return false;
  bool seen[25]{};
  uint64_t schema = 0, purpose = 0, environment = 0, grantVersion = 0;
  uint64_t bindingMode = 0, contractMode = 0, entitlement = 0;
  uint64_t issuedAt = 0, validFrom = 0, validUntil = 0;
  uint64_t sessionLimit = 0, runtimeLimit = 0, checkpoint = 0;
  bool authorizationRequired = false;
  bool authorizationRequiredPresent = false;
  AuthorizationSnapshot snapshot{};
  while (!cbor_value_at_end(&map)) {
    int64_t key = 0;
    if (!readMapKey(map, key) || key < 1 || key > 24 || seen[key]) {
      reasonCode = "AUTH_PAYLOAD_DUPLICATE_OR_UNKNOWN";
      return false;
    }
    seen[key] = true;
    if (cbor_value_advance(&map) != CborNoError) return false;
    bool ok = true;
    switch (key) {
      case 1: ok = getUint(map, schema); break;
      case 2: ok = getUint(map, purpose); break;
      case 3: ok = getUint(map, environment); break;
      case 4: ok = copyText(map, snapshot.grantId, sizeof(snapshot.grantId)); break;
      case 5: ok = getUint(map, grantVersion); break;
      case 6: ok = getUint(map, bindingMode); break;
      case 7: ok = copyText(map, snapshot.boardId, sizeof(snapshot.boardId)); break;
      case 9: ok = copyText(map, snapshot.contractId, sizeof(snapshot.contractId)); break;
      case 10: ok = getUint(map, contractMode); break;
      case 11: ok = getUint(map, entitlement); break;
      case 12: ok = getUint(map, issuedAt); break;
      case 13: ok = getUint(map, validFrom); break;
      case 14: ok = getUint(map, validUntil); break;
      case 15: ok = copyText(map, snapshot.quotaPeriodId, sizeof(snapshot.quotaPeriodId)); break;
      case 16: ok = getUint(map, sessionLimit); break;
      case 17: ok = getUint(map, runtimeLimit); break;
      case 18: ok = copyText(map, snapshot.quotaUpdateId, sizeof(snapshot.quotaUpdateId)); break;
      case 19:
        ok = getUint(map, checkpoint);
        snapshot.offlineCheckpointIntervalSec = static_cast<uint32_t>(checkpoint);
        break;
      case 20:
        ok = cbor_value_is_boolean(&map) && cbor_value_get_boolean(&map, &authorizationRequired) == CborNoError;
        authorizationRequiredPresent = ok;
        break;
      case 21: ok = copyBytes(map, out.requestNonce, sizeof(out.requestNonce), out.requestNonceLength); break;
      case 22: ok = copyText(map, out.responseId, sizeof(out.responseId)); break;
      case 23: ok = getUint(map, out.serverTimeUtc); break;
      case 24: ok = getUint(map, out.responseExpiresAt); break;
      default: break;
    }
    if (!ok || cbor_value_advance(&map) != CborNoError) {
      reasonCode = "AUTH_PAYLOAD_FIELD_INVALID";
      return false;
    }
  }
  if (schema != 2 || environment != 1 || !seen[1] || !seen[2] || !seen[3] || !seen[5] ||
      !seen[6] || bindingMode != 1 || seen[8] || !seen[7] || !seen[12] ||
      snapshot.boardId[0] == '\0' || !expectedBoardId ||
      strcmp(snapshot.boardId, expectedBoardId) != 0) {
    reasonCode = "AUTH_PAYLOAD_BINDING_INVALID";
    return false;
  }
  if (purpose < 1 || purpose > 4 || grantVersion == 0 ||
      sessionLimit > kMaxUint32 || runtimeLimit > kMaxUint32 || checkpoint > kMaxUint32) {
    reasonCode = "AUTH_PAYLOAD_RANGE_INVALID";
    return false;
  }
  const AuthorizationPurpose parsedPurpose = static_cast<AuthorizationPurpose>(purpose);
  if (parsedPurpose == AuthorizationPurpose::ONLINE_CHECK) {
    if (!seen[21] || !seen[22] || !seen[23] || !seen[24] ||
        out.requestNonceLength != sizeof(out.requestNonce) ||
        out.responseId[0] == '\0' || out.responseExpiresAt < out.serverTimeUtc) {
      reasonCode = "AUTH_ONLINE_CHECK_INVALID";
      return false;
    }
    out.purpose = parsedPurpose;
    out.grantVersion = grantVersion;
    out.snapshot = AuthorizationSnapshot{};
    reasonCode = "NONE";
    return true;
  }
  if (parsedPurpose == AuthorizationPurpose::INITIAL_AUTH ||
      parsedPurpose == AuthorizationPurpose::AUTH_UPDATE) {
    if (!seen[4] || !seen[6] || !seen[9] || !seen[10] || !seen[11] || !seen[13] ||
        !seen[14] || !seen[15] || !seen[16] || !seen[17] || !seen[18] || !seen[19] ||
        !authorizationRequiredPresent || checkpoint < 60 || checkpoint > 600) {
      reasonCode = "AUTH_REQUIRED_FIELD_MISSING";
      return false;
    }
  } else if (parsedPurpose == AuthorizationPurpose::QUOTA_TOPUP) {
    if (!seen[4] || !seen[6] || !seen[9] || !seen[10] || !seen[11] || !seen[15] ||
        !seen[16] || !seen[17] || !seen[18] || seen[19]) {
      reasonCode = "AUTH_REQUIRED_FIELD_MISSING";
      return false;
    }
  }
  const bool fullAuthorizationFields =
      parsedPurpose == AuthorizationPurpose::INITIAL_AUTH ||
      parsedPurpose == AuthorizationPurpose::AUTH_UPDATE;
  if (contractMode < 1 || contractMode > 2 || entitlement < 1 || entitlement > 4 ||
      (fullAuthorizationFields && validUntil == 0 && contractMode == 2 &&
       entitlement != static_cast<uint64_t>(AuthorizationEntitlement::PAID_OFF))) {
    reasonCode = "AUTH_PAYLOAD_ENUM_INVALID";
    return false;
  }
  if (fullAuthorizationFields && validFrom > validUntil && validUntil != 0) {
    reasonCode = "AUTH_PAYLOAD_TIME_INVALID";
    return false;
  }
  if ((parsedPurpose == AuthorizationPurpose::INITIAL_AUTH || parsedPurpose == AuthorizationPurpose::AUTH_UPDATE) &&
      !authorizationRequiredPresent) {
    reasonCode = "AUTH_REQUIRED_FIELD_MISSING";
    return false;
  }
  if ((parsedPurpose == AuthorizationPurpose::QUOTA_TOPUP || parsedPurpose == AuthorizationPurpose::ONLINE_CHECK) &&
      authorizationRequiredPresent) {
    reasonCode = "AUTH_REQUIRED_FIELD_FORBIDDEN";
    return false;
  }
  out.purpose = parsedPurpose;
  out.grantVersion = grantVersion;
  out.snapshot.present = true;
  out.authorizationRequiredPresent = authorizationRequiredPresent;
  out.snapshot.authorizationRequired = authorizationRequired;
  out.snapshot.contractMode = static_cast<AuthorizationContractMode>(contractMode);
  out.snapshot.entitlement = static_cast<AuthorizationEntitlement>(entitlement);
  out.snapshot.grantVersion = grantVersion;
  out.snapshot.validFromUtc = validFrom;
  out.snapshot.validUntilUtc = validUntil;
  out.snapshot.offlineSessionLimit = static_cast<uint32_t>(sessionLimit);
  out.snapshot.offlineRuntimeLimitSec = static_cast<uint32_t>(runtimeLimit);
  out.snapshot.offlineCheckpointIntervalSec = static_cast<uint32_t>(checkpoint);
  out.snapshot = snapshot;
  out.snapshot.present = true;
  out.snapshot.authorizationRequired = authorizationRequired;
  out.snapshot.contractMode = static_cast<AuthorizationContractMode>(contractMode);
  out.snapshot.entitlement = static_cast<AuthorizationEntitlement>(entitlement);
  out.snapshot.grantVersion = grantVersion;
  out.snapshot.validFromUtc = validFrom;
  out.snapshot.validUntilUtc = validUntil;
  out.snapshot.offlineSessionLimit = static_cast<uint32_t>(sessionLimit);
  out.snapshot.offlineRuntimeLimitSec = static_cast<uint32_t>(runtimeLimit);
  out.snapshot.offlineCheckpointIntervalSec = static_cast<uint32_t>(checkpoint);
  if ((parsedPurpose == AuthorizationPurpose::INITIAL_AUTH ||
       parsedPurpose == AuthorizationPurpose::AUTH_UPDATE) &&
      !authorizationRequired &&
      (contractMode != static_cast<uint64_t>(AuthorizationContractMode::FULL_PAID) &&
       entitlement != static_cast<uint64_t>(AuthorizationEntitlement::PAID_OFF))) {
    reasonCode = "AUTH_LONG_TERM_RULE_INVALID";
    return false;
  }
  if (!authorizationRequired && (sessionLimit != 0 || runtimeLimit != 0)) {
    reasonCode = "AUTH_QUOTA_FORBIDDEN";
    return false;
  }
  reasonCode = "NONE";
  return true;
}
