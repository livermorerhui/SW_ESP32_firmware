#include <cassert>
#include <cstdio>
#include <cstring>

#include "Preferences.h"
#include "auth/AuthorizationStore.h"

namespace {

AuthorizationSnapshot snapshot(uint64_t grantVersion) {
  AuthorizationSnapshot value{};
  value.present = true;
  value.authorizationRequired = true;
  value.contractMode = AuthorizationContractMode::INSTALLMENT;
  value.entitlement = AuthorizationEntitlement::ACTIVE;
  value.grantVersion = grantVersion;
  value.offlineSessionLimit = 10;
  value.offlineRuntimeLimitSec = 3600;
  std::strcpy(value.boardId, "BOARD");
  std::strcpy(value.grantId, grantVersion == 1 ? "G1" : "G2");
  std::strcpy(value.contractId, "C1");
  std::strcpy(value.quotaPeriodId, "2026-11");
  return value;
}

AuthorizationUsage usage(uint32_t sessions, uint32_t seconds, uint64_t grantVersion) {
  AuthorizationUsage value{};
  value.usedSessionCount = sessions;
  value.usedRuntimeSec = seconds;
  value.grantVersion = grantVersion;
  std::strcpy(value.quotaPeriodId, "2026-11");
  return value;
}

void assertReady(AuthorizationStore& store, const AuthorizationSnapshot& expectedSnapshot,
                 const AuthorizationUsage& expectedUsage) {
  AuthorizationSnapshot loadedSnapshot{};
  AuthorizationUsage loadedUsage{};
  assert(store.load(loadedSnapshot, loadedUsage));
  assert(store.loadStatus() == AuthorizationStoreLoadStatus::READY);
  assert(loadedSnapshot.grantVersion == expectedSnapshot.grantVersion);
  assert(loadedUsage.usedSessionCount == expectedUsage.usedSessionCount);
  assert(loadedUsage.usedRuntimeSec == expectedUsage.usedRuntimeSec);
}

void testCommittedPairAndUsageCheckpoint() {
  Preferences::reset();
  AuthorizationStore store;
  assert(store.begin());
  const auto first = snapshot(1);
  const auto firstUsage = usage(1, 100, 1);
  assert(store.saveSnapshotAndUsage(first, firstUsage));
  assertReady(store, first, firstUsage);

  const auto secondUsage = usage(1, 200, 1);
  assert(store.saveUsage(secondUsage));
  AuthorizationStore reboot;
  assert(reboot.begin());
  assertReady(reboot, first, secondUsage);
}

void testPowerLossBeforeAuthWriteRetainsOldPair() {
  Preferences::reset();
  AuthorizationStore store;
  assert(store.begin());
  const auto first = snapshot(1);
  const auto firstUsage = usage(1, 100, 1);
  assert(store.saveSnapshotAndUsage(first, firstUsage));

  Preferences::failPutAtCall = Preferences::putCalls + 1;
  assert(!store.saveSnapshotAndUsage(snapshot(2), usage(0, 0, 2)));
  AuthorizationStore reboot;
  assert(reboot.begin());
  AuthorizationSnapshot loadedSnapshot{};
  AuthorizationUsage loadedUsage{};
  assert(reboot.load(loadedSnapshot, loadedUsage));
  assert(reboot.loadStatus() == AuthorizationStoreLoadStatus::READY);
  assert(loadedSnapshot.grantVersion == 1);
  assert(loadedUsage.usedRuntimeSec == 100);
}

void testPowerLossAfterUsageWriteRetainsOldPairAndReportsMismatch() {
  Preferences::reset();
  AuthorizationStore store;
  assert(store.begin());
  const auto first = snapshot(1);
  const auto firstUsage = usage(1, 100, 1);
  assert(store.saveSnapshotAndUsage(first, firstUsage));

  // The next pair writes auth first, then usage. Fail the usage put.
  Preferences::failPutAtCall = Preferences::putCalls + 2;
  assert(!store.saveSnapshotAndUsage(snapshot(2), usage(0, 0, 2)));
  AuthorizationStore reboot;
  assert(reboot.begin());
  AuthorizationSnapshot loadedSnapshot{};
  AuthorizationUsage loadedUsage{};
  assert(reboot.load(loadedSnapshot, loadedUsage));
  assert(reboot.loadStatus() == AuthorizationStoreLoadStatus::GENERATION_MISMATCH);
  assert(loadedSnapshot.grantVersion == 1);
  assert(loadedUsage.usedRuntimeSec == 100);
}

void testCommitWriteFailureDoesNotPublishNewPair() {
  Preferences::reset();
  AuthorizationStore store;
  assert(store.begin());
  const auto first = snapshot(1);
  const auto firstUsage = usage(1, 100, 1);
  assert(store.saveSnapshotAndUsage(first, firstUsage));

  // Auth and usage are written, but the commit marker is interrupted.
  Preferences::failPutAtCall = Preferences::putCalls + 3;
  assert(!store.saveSnapshotAndUsage(snapshot(2), usage(0, 0, 2)));
  AuthorizationStore reboot;
  assert(reboot.begin());
  AuthorizationSnapshot loadedSnapshot{};
  AuthorizationUsage loadedUsage{};
  assert(reboot.load(loadedSnapshot, loadedUsage));
  assert(reboot.loadStatus() == AuthorizationStoreLoadStatus::GENERATION_MISMATCH);
  assert(loadedSnapshot.grantVersion == 1);
  assert(loadedUsage.usedRuntimeSec == 100);
}

void testGenerationConflictWithoutMatchingPairIsRejected() {
  Preferences::reset();
  AuthorizationStore store;
  assert(store.begin());
  const auto first = snapshot(1);
  const auto firstUsage = usage(1, 100, 1);
  assert(store.saveSnapshotAndUsage(first, firstUsage));

  // Simulate a conflicting newer auth record with the old committed usage.
  Preferences::failPutAtCall = Preferences::putCalls + 2;
  assert(!store.saveSnapshotAndUsage(snapshot(2), usage(0, 0, 2)));
  Preferences::failPutAtCall = -1;
  AuthorizationStore reboot;
  assert(reboot.begin());
  AuthorizationSnapshot loadedSnapshot{};
  AuthorizationUsage loadedUsage{};
  assert(reboot.load(loadedSnapshot, loadedUsage));
  assert(reboot.loadStatus() == AuthorizationStoreLoadStatus::GENERATION_MISMATCH);
  assert(loadedSnapshot.grantVersion == 1);
  assert(loadedUsage.grantVersion == 1);
}

}  // namespace

int main() {
  testCommittedPairAndUsageCheckpoint();
  testPowerLossBeforeAuthWriteRetainsOldPair();
  testPowerLossAfterUsageWriteRetainsOldPairAndReportsMismatch();
  testCommitWriteFailureDoesNotPublishNewPair();
  testGenerationConflictWithoutMatchingPairIsRejected();
  std::puts("authorization store tests passed");
  return 0;
}
