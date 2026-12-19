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

// Cut the power before the first, second and third key write of a new pair.
// In every case the previous pair must stay in force, and the device must
// still accept the retried authorization, a later authorization and usage
// checkpoints after reboot.
void testInterruptedWriteKeepsOldPairAndAllowsLaterWrites() {
  for (int cut = 1; cut <= 3; ++cut) {
    Preferences::reset();
    AuthorizationStore store;
    assert(store.begin());
    const auto first = snapshot(1);
    const auto firstUsage = usage(1, 100, 1);
    assert(store.saveSnapshotAndUsage(first, firstUsage));

    Preferences::failPutAtCall = Preferences::putCalls + cut;
    assert(!store.saveSnapshotAndUsage(snapshot(2), usage(0, 0, 2)));
    Preferences::failPutAtCall = -1;

    AuthorizationStore reboot;
    assert(reboot.begin());
    assertReady(reboot, first, firstUsage);

    const auto checkpoint = usage(2, 160, 1);
    assert(reboot.saveUsage(checkpoint));
    assertReady(reboot, first, checkpoint);

    const auto second = snapshot(2);
    const auto secondUsage = usage(0, 0, 2);
    assert(reboot.saveSnapshotAndUsage(second, secondUsage));
    AuthorizationStore rebootAgain;
    assert(rebootAgain.begin());
    assertReady(rebootAgain, second, secondUsage);

    const auto third = snapshot(3);
    const auto thirdUsage = usage(0, 0, 3);
    assert(rebootAgain.saveSnapshotAndUsage(third, thirdUsage));
    assertReady(rebootAgain, third, thirdUsage);
  }
}

// Repeated interruptions must not wear the store into a dead end either.
void testRepeatedInterruptionsNeverBlockWrites() {
  Preferences::reset();
  AuthorizationStore store;
  assert(store.begin());
  auto current = snapshot(1);
  auto currentUsage = usage(0, 0, 1);
  assert(store.saveSnapshotAndUsage(current, currentUsage));
  for (uint64_t version = 2; version < 12; ++version) {
    for (int cut = 1; cut <= 3; ++cut) {
      Preferences::failPutAtCall = Preferences::putCalls + cut;
      assert(!store.saveSnapshotAndUsage(snapshot(version), usage(0, 0, version)));
      Preferences::failPutAtCall = -1;
      assertReady(store, current, currentUsage);
    }
    current = snapshot(version);
    currentUsage = usage(0, 0, version);
    assert(store.saveSnapshotAndUsage(current, currentUsage));
    assertReady(store, current, currentUsage);
  }
}

// The very first write has no previous pair. Interrupting it leaves the
// store blank, and the device can still be activated afterwards.
void testInterruptedFirstWriteLeavesStoreBlank() {
  for (int cut = 1; cut <= 3; ++cut) {
    Preferences::reset();
    AuthorizationStore store;
    assert(store.begin());
    Preferences::failPutAtCall = Preferences::putCalls + cut;
    assert(!store.saveSnapshotAndUsage(snapshot(1), usage(0, 0, 1)));
    Preferences::failPutAtCall = -1;

    AuthorizationStore reboot;
    assert(reboot.begin());
    AuthorizationSnapshot loadedSnapshot{};
    AuthorizationUsage loadedUsage{};
    assert(!reboot.load(loadedSnapshot, loadedUsage));
    assert(reboot.loadStatus() == AuthorizationStoreLoadStatus::BLANK);
    assert(!loadedSnapshot.present);

    const auto first = snapshot(1);
    const auto firstUsage = usage(0, 0, 1);
    assert(reboot.saveSnapshotAndUsage(first, firstUsage));
    assertReady(reboot, first, firstUsage);
  }
}

void corruptKey(const char* key) {
  auto it = Preferences::values.find(key);
  assert(it != Preferences::values.end());
  // Byte 8 is inside the generation field, which the checksum covers.
  it->second.bytes.at(8) ^= 0xFF;
}

// The newest committed pair is damaged: fall back to the previous committed
// pair, say so, and keep accepting writes.
void testDamagedNewestPairFallsBackToPreviousPair() {
  Preferences::reset();
  AuthorizationStore store;
  assert(store.begin());
  const auto first = snapshot(1);
  const auto firstUsage = usage(1, 100, 1);
  assert(store.saveSnapshotAndUsage(first, firstUsage));   // slots a
  assert(store.saveSnapshotAndUsage(snapshot(2), usage(0, 0, 2)));  // slots b
  corruptKey("auth_b");

  AuthorizationStore reboot;
  assert(reboot.begin());
  AuthorizationSnapshot loadedSnapshot{};
  AuthorizationUsage loadedUsage{};
  assert(reboot.load(loadedSnapshot, loadedUsage));
  assert(reboot.loadStatus() == AuthorizationStoreLoadStatus::RECOVERED_PREVIOUS_PAIR);
  assert(loadedSnapshot.grantVersion == 1);
  assert(loadedUsage.usedRuntimeSec == 100);

  const auto second = snapshot(2);
  const auto secondUsage = usage(0, 0, 2);
  assert(reboot.saveSnapshotAndUsage(second, secondUsage));
  assertReady(reboot, second, secondUsage);
}

// No committed pair can be read at all: loading fails closed, usage cannot be
// written, and only a newly verified authorization brings the store back.
void testNoReadablePairFailsClosedUntilNewAuthorization() {
  Preferences::reset();
  AuthorizationStore store;
  assert(store.begin());
  assert(store.saveSnapshotAndUsage(snapshot(1), usage(1, 100, 1)));
  corruptKey("auth_a");

  AuthorizationStore reboot;
  assert(reboot.begin());
  AuthorizationSnapshot loadedSnapshot{};
  AuthorizationUsage loadedUsage{};
  assert(!reboot.load(loadedSnapshot, loadedUsage));
  assert(reboot.loadStatus() == AuthorizationStoreLoadStatus::GENERATION_MISMATCH);
  assert(!loadedSnapshot.present);
  assert(!reboot.saveUsage(usage(2, 200, 1)));
  assert(!reboot.saveSnapshot(snapshot(1)));

  const auto second = snapshot(2);
  const auto secondUsage = usage(0, 0, 2);
  assert(reboot.saveSnapshotAndUsage(second, secondUsage));
  AuthorizationStore rebootAgain;
  assert(rebootAgain.begin());
  assertReady(rebootAgain, second, secondUsage);
}

}  // namespace

int main() {
  testCommittedPairAndUsageCheckpoint();
  testPowerLossBeforeAuthWriteRetainsOldPair();
  testInterruptedWriteKeepsOldPairAndAllowsLaterWrites();
  testRepeatedInterruptionsNeverBlockWrites();
  testInterruptedFirstWriteLeavesStoreBlank();
  testDamagedNewestPairFallsBackToPreviousPair();
  testNoReadablePairFailsClosedUntilNewAuthorization();
  std::puts("authorization store tests passed");
  return 0;
}
