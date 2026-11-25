#include <cassert>
#include <cstdio>

#include "auth/AuthorizationUsageMeter.h"

namespace {
void testSessionStartAndFiveMinuteCheckpoint() {
  AuthorizationUsageMeter meter;
  meter.reset({200, 600, 300}, {0, 0}, 0);

  auto update = meter.poll(true, true, 0);
  assert(update.sessionStart);
  assert(update.checkpointDue);
  meter.acknowledgeSessionStart();
  // A retried ACK must be idempotent and cannot consume a second session.
  meter.acknowledgeSessionStart();

  update = meter.poll(true, true, 299000);
  assert(update.runtimeSeconds == 299);
  assert(!update.checkpointDue);
  update = meter.poll(true, true, 300000);
  assert(update.runtimeSeconds == 300);
  assert(update.checkpointDue);
  meter.acknowledgeRuntimeSeconds(300);
  assert(meter.pendingRuntimeSeconds() == 0);
  update = meter.poll(true, true, 600000);
  assert(update.runtimeSeconds == 300);
  meter.acknowledgeRuntimeSeconds(300);
  update = meter.poll(true, true, 900000);
  assert(update.runtimeSeconds == 0);
}

void testStopFlushesPartialCheckpointAndRetryPreservesPending() {
  AuthorizationUsageMeter meter;
  meter.reset({200, 180000, 300}, {0, 0}, 1000);
  (void)meter.poll(true, true, 1000);
  meter.acknowledgeSessionStart();
  auto update = meter.poll(true, true, 61000);
  assert(update.runtimeSeconds == 60);
  assert(!update.checkpointDue);

  update = meter.poll(true, false, 61001);
  assert(update.checkpointDue);
  assert(update.runtimeSeconds == 60);
  // A failed UsageSlot write must not lose the pending seconds.
  assert(meter.pendingRuntimeSeconds() == 60);
  meter.acknowledgeRuntimeSeconds(60);
  assert(meter.pendingRuntimeSeconds() == 0);
}

void testOnlineTransitionFlushesPendingRuntime() {
  AuthorizationUsageMeter meter;
  meter.reset({200, 180000, 300}, {0, 0}, 0);
  (void)meter.poll(true, true, 0);
  meter.acknowledgeSessionStart();
  (void)meter.poll(true, true, 61000);
  auto update = meter.poll(false, true, 61001);
  assert(update.runtimeSeconds == 61);
  assert(update.checkpointDue);
  meter.acknowledgeRuntimeSeconds(update.runtimeSeconds);
  assert(meter.pendingRuntimeSeconds() == 0);
}

void testQuotaClampAndMillisWrap() {
  AuthorizationUsageMeter meter;
  meter.reset({200, 100, 300}, {0, 95}, 0xfffffff0U);
  (void)meter.poll(true, true, 0xfffffff0U);
  auto update = meter.poll(true, true, 4000U);
  assert(update.runtimeSeconds == 4);
  assert(update.runtimeSeconds <= 5);
}
}  // namespace

int main() {
  testSessionStartAndFiveMinuteCheckpoint();
  testStopFlushesPartialCheckpointAndRetryPreservesPending();
  testOnlineTransitionFlushesPendingRuntime();
  testQuotaClampAndMillisWrap();
  std::puts("authorization usage meter tests passed");
  return 0;
}
