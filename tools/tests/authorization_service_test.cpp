// Host tests for the authorization decision. They drive the real service,
// store and usage meter against an in-memory Preferences stub.
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "Preferences.h"
#include "auth/AuthorizationService.h"
#include "auth/AuthorizationVerifier.h"
#include "core/FirmwareDeviceIdentityProvider.h"

bool FirmwareDeviceIdentityProvider::readFromEfuse(String& out) {
  out = String("BOARD");
  return true;
}

namespace {

#define CHECK(condition)                                                     \
  do {                                                                       \
    if (!(condition)) {                                                      \
      std::printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition);     \
      std::exit(1);                                                          \
    }                                                                        \
  } while (0)

constexpr uint32_t kSessionLimit = 3;
constexpr uint32_t kRuntimeLimitSec = 100;

AuthorizationVerifiedMessage grant(uint64_t version, uint64_t validUntilUtc,
                                   AuthorizationPurpose purpose =
                                       AuthorizationPurpose::AUTH_UPDATE) {
  AuthorizationVerifiedMessage message{};
  message.purpose = purpose;
  message.grantVersion = version;
  message.authorizationRequiredPresent = true;
  AuthorizationSnapshot& snapshot = message.snapshot;
  snapshot.present = true;
  snapshot.authorizationRequired = true;
  snapshot.contractMode = AuthorizationContractMode::INSTALLMENT;
  snapshot.entitlement = AuthorizationEntitlement::ACTIVE;
  snapshot.grantVersion = version;
  snapshot.validFromUtc = 1;
  snapshot.validUntilUtc = validUntilUtc;
  snapshot.offlineSessionLimit = kSessionLimit;
  snapshot.offlineRuntimeLimitSec = kRuntimeLimitSec;
  snapshot.offlineCheckpointIntervalSec = 60;
  std::strcpy(snapshot.boardId, "BOARD");
  std::snprintf(snapshot.grantId, sizeof(snapshot.grantId), "G%d",
                static_cast<int>(version));
  std::strcpy(snapshot.contractId, "C1");
  std::strcpy(snapshot.quotaPeriodId, "2026-12");
  std::strcpy(snapshot.quotaUpdateId, "Q1");
  return message;
}

// What the server sends once the contract is paid off: no authorization
// required, no end date, no offline limits.
AuthorizationVerifiedMessage paidOffGrant(uint64_t version) {
  AuthorizationVerifiedMessage message = grant(version, 0);
  message.snapshot.authorizationRequired = false;
  message.snapshot.entitlement = AuthorizationEntitlement::PAID_OFF;
  message.snapshot.offlineSessionLimit = 0;
  message.snapshot.offlineRuntimeLimitSec = 0;
  message.snapshot.offlineCheckpointIntervalSec = 300;
  return message;
}

AuthorizationVerifiedMessage onlineCheck(uint64_t version, uint64_t serverTimeUtc,
                                         const char* responseId) {
  AuthorizationVerifiedMessage message{};
  message.purpose = AuthorizationPurpose::ONLINE_CHECK;
  message.grantVersion = version;
  message.serverTimeUtc = serverTimeUtc;
  message.responseExpiresAt = serverTimeUtc + 600;
  std::strcpy(message.responseId, responseId);
  return message;
}

bool apply(AuthorizationService& service, const AuthorizationVerifiedMessage& message) {
  const char* reasonCode = "";
  return service.applyVerifiedMessage(message, reasonCode);
}

bool reasonIs(const AuthorizationService& service, const char* expected) {
  return std::strcmp(service.authorizationReasonCode(), expected) == 0;
}

void setWaveOutput(AuthorizationService& service, bool active) {
  Event event{};
  event.type = EventType::WAVE_OUTPUT;
  event.waveOutputActive = active;
  event.ts_ms = static_cast<uint32_t>(millis());
  service.onEvent(event);
}

// One vibration session of the given length, ticked like the main loop.
void runSession(AuthorizationService& service, uint32_t seconds) {
  setWaveOutput(service, true);
  service.tick(millis());
  for (uint32_t step = 0; step < seconds * 50; ++step) {
    authorizationTestNowMs += 20;
    service.tick(millis());
  }
  setWaveOutput(service, false);
  service.tick(millis());
}

void resetWorld() {
  Preferences::reset();
  authorizationTestNowMs = 0;
}

// Blocker 2: an exhausted offline quota must stop offline use only.
void testOfflineQuotaLimitsOfflineUseOnly() {
  resetWorld();
  AuthorizationService service;
  CHECK(service.begin());
  CHECK(apply(service, grant(1, 0, AuthorizationPurpose::INITIAL_AUTH)));
  CHECK(service.startupAllowed());

  CHECK(service.enterOffline(1));
  runSession(service, kRuntimeLimitSec + 50);
  CHECK(service.usage().usedRuntimeSec == kRuntimeLimitSec);
  CHECK(!service.startupAllowed());
  CHECK(!service.runtimeAllowed());
  CHECK(reasonIs(service, "QUOTA_EXHAUSTED"));

  // Next connection: offline is refused, the verified online check restores use.
  service.beginConnectionVerification();
  CHECK(!service.startupAllowed());
  CHECK(reasonIs(service, "CONNECTION_UNVERIFIED"));
  CHECK(!service.enterOffline(2));
  CHECK(!service.startupAllowed());
  CHECK(apply(service, onlineCheck(1, 2000, "R1")));
  CHECK(service.startupAllowed());
  CHECK(reasonIs(service, "NONE"));

  // Online use is not metered and is not cut by the offline quota.
  runSession(service, 500);
  CHECK(service.runtimeAllowed());
  CHECK(service.usage().usedRuntimeSec == kRuntimeLimitSec);

  // The quota is still spent: going offline again stays refused.
  service.beginConnectionVerification();
  CHECK(!service.enterOffline(3));

  // A same-period authorization update must not hand the quota back.
  CHECK(apply(service, grant(2, 0)));
  CHECK(service.startupAllowed());
  CHECK(service.usage().usedRuntimeSec == kRuntimeLimitSec);
  service.beginConnectionVerification();
  CHECK(!service.enterOffline(4));
}

// Blocker 3: the end date is enforced against verified server time.
void testExpiryIsEnforcedFromVerifiedServerTime() {
  resetWorld();
  {
    AuthorizationService service;
    CHECK(service.begin());
    CHECK(apply(service, grant(1, 1000, AuthorizationPurpose::INITIAL_AUTH)));
    CHECK(service.startupAllowed());

    service.beginConnectionVerification();
    CHECK(apply(service, onlineCheck(1, 999, "R1")));
    CHECK(service.startupAllowed());

    service.beginConnectionVerification();
    CHECK(apply(service, onlineCheck(1, 1000, "R2")));
    CHECK(!service.startupAllowed());
    CHECK(!service.runtimeAllowed());
    CHECK(reasonIs(service, "AUTHORIZATION_EXPIRED"));
    CHECK(!service.enterOffline(1));
  }
  {
    // The last verified time survives a reboot, so switching the device off
    // and using it offline does not bring an expired authorization back.
    AuthorizationService rebooted;
    CHECK(rebooted.begin());
    CHECK(!rebooted.startupAllowed());
    CHECK(reasonIs(rebooted, "AUTHORIZATION_EXPIRED"));
    rebooted.beginConnectionVerification();
    CHECK(!rebooted.enterOffline(2));
    CHECK(reasonIs(rebooted, "AUTHORIZATION_EXPIRED"));

    // A renewed authorization with a later end date restores use.
    CHECK(apply(rebooted, grant(2, 5000)));
    CHECK(rebooted.startupAllowed());
    CHECK(reasonIs(rebooted, "NONE"));
  }
}

// A paid-off device has no end date and must never expire.
void testPaidOffAuthorizationClearsExpiry() {
  resetWorld();
  AuthorizationService service;
  CHECK(service.begin());
  CHECK(apply(service, grant(1, 1000, AuthorizationPurpose::INITIAL_AUTH)));
  service.beginConnectionVerification();
  CHECK(apply(service, onlineCheck(1, 4000, "R1")));
  CHECK(reasonIs(service, "AUTHORIZATION_EXPIRED"));

  CHECK(apply(service, paidOffGrant(2)));
  CHECK(service.startupAllowed());
  CHECK(reasonIs(service, "LEGACY_NOT_REQUIRED"));
  AuthorizationService rebooted;
  CHECK(rebooted.begin());
  CHECK(rebooted.startupAllowed());
  CHECK(!rebooted.authorizationRequired());
}

// Blocker 1, seen from the service: a power cut while a new authorization is
// being written must leave the device usable and able to take it again.
void testPowerCutWhileSavingAuthorizationIsRecoverable() {
  for (int cut = 1; cut <= 3; ++cut) {
    resetWorld();
    {
      AuthorizationService service;
      CHECK(service.begin());
      CHECK(apply(service, grant(1, 0, AuthorizationPurpose::INITIAL_AUTH)));
      Preferences::failPutAtCall = Preferences::putCalls + cut;
      CHECK(!apply(service, grant(2, 0)));
      Preferences::failPutAtCall = -1;
    }
    AuthorizationService rebooted;
    CHECK(rebooted.begin());
    CHECK(reasonIs(rebooted, "CONNECTION_UNVERIFIED"));
    CHECK(rebooted.snapshot().grantVersion == 1);

    rebooted.beginConnectionVerification();
    CHECK(apply(rebooted, grant(2, 0)));
    CHECK(rebooted.startupAllowed());
    CHECK(rebooted.snapshot().grantVersion == 2);

    // Offline usage keeps being recorded after the recovery.
    rebooted.beginConnectionVerification();
    CHECK(rebooted.enterOffline(1));
    runSession(rebooted, 70);
    CHECK(rebooted.usage().usedSessionCount == 1);
    CHECK(rebooted.usage().usedRuntimeSec == 70);
    AuthorizationService rebootedAgain;
    CHECK(rebootedAgain.begin());
    CHECK(rebootedAgain.usage().usedRuntimeSec == 70);
  }
}

// Damaged storage stays blocked on every later check, until a newly verified
// authorization is saved.
void testDamagedStorageStaysBlockedUntilNewAuthorization() {
  resetWorld();
  {
    AuthorizationService service;
    CHECK(service.begin());
    CHECK(apply(service, grant(1, 0, AuthorizationPurpose::INITIAL_AUTH)));
  }
  Preferences::values.at("auth_a").bytes.at(8) ^= 0xFF;

  AuthorizationService rebooted;
  CHECK(rebooted.begin());
  CHECK(!rebooted.startupAllowed());
  CHECK(reasonIs(rebooted, "STORAGE_GENERATION_MISMATCH"));
  rebooted.beginConnectionVerification();
  CHECK(!rebooted.enterOffline(1));
  CHECK(!rebooted.startupAllowed());
  CHECK(reasonIs(rebooted, "STORAGE_GENERATION_MISMATCH"));

  CHECK(apply(rebooted, grant(2, 0)));
  CHECK(rebooted.startupAllowed());
  CHECK(reasonIs(rebooted, "NONE"));
}

// A device that never received an authorization keeps working as before.
void testBlankDeviceStaysUnmanaged() {
  resetWorld();
  AuthorizationService service;
  CHECK(service.begin());
  CHECK(service.startupAllowed());
  CHECK(reasonIs(service, "LEGACY_NOT_REQUIRED"));
}

}  // namespace

int main() {
  testOfflineQuotaLimitsOfflineUseOnly();
  testExpiryIsEnforcedFromVerifiedServerTime();
  testPaidOffAuthorizationClearsExpiry();
  testPowerCutWhileSavingAuthorizationIsRecoverable();
  testDamagedStorageStaysBlockedUntilNewAuthorization();
  testBlankDeviceStaysUnmanaged();
  std::puts("authorization service tests passed");
  return 0;
}
