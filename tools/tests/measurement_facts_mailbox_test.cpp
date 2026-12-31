// Host tests for MeasurementFactsMailbox (docs/firmware_architecture.md §6.6).
//
// 1. Every published field reads back unchanged.
// 2. laserAvailable() checks the sample age when read, with the published limit.
// 3. publish() waits for the state machine lock.
// 4. Two threads: a reader holding the state machine lock never sees fields
//    from two different publications (also run under ThreadSanitizer).

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <thread>

#include "core/MeasurementFactsMailbox.h"

uint32_t g_fakeNowMs = 0;

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond)                                                        \
  do {                                                                     \
    ++g_checks;                                                            \
    if (!(cond)) {                                                         \
      ++g_failures;                                                        \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
    }                                                                      \
  } while (0)

static MeasurementFactsSnapshot patterned(bool flag) {
  MeasurementFactsSnapshot facts{};
  facts.userPresent = flag;
  facts.baselineReady = flag;
  facts.stableWeightKg = flag ? 61.5f : 0.0f;
  facts.platformModel = flag ? PlatformModel::PLUS : PlatformModel::BASE;
  facts.laserInstalled = flag;
  facts.laserProfileConfigured = flag;
  facts.laserAvailableIgnoringAge = flag;
  facts.sampleAtMs = flag ? 1000 : 0;
  facts.sampleFreshnessLimitMs = flag ? 500 : 0;
  facts.measurementHealth = flag ? MeasurementHealthState::READY : MeasurementHealthState::FAULT;
  facts.measurementFaultConfirmed = flag;
  facts.measurementStartupResolved = flag;
  facts.configurationValid = flag;
  facts.startConfigurationComplete = flag;
  facts.protectedStartPolicyAvailable = flag;
  return facts;
}

static void roundTrip() {
  MeasurementFactsMailbox mailbox;
  mailbox.publish(patterned(true));
  CHECK(mailbox.isUserPresent());
  CHECK(mailbox.baselineReady());
  CHECK(mailbox.stableWeightKg() == 61.5f);
  CHECK(mailbox.platformModel() == PlatformModel::PLUS);
  CHECK(mailbox.laserInstalled());
  CHECK(mailbox.laserProfileConfigured());
  CHECK(mailbox.measurementHealth() == MeasurementHealthState::READY);
  CHECK(mailbox.measurementFaultConfirmed());
  CHECK(mailbox.measurementStartupResolved());
  CHECK(mailbox.configurationValid());
  CHECK(mailbox.startConfigurationComplete());
  CHECK(mailbox.protectedStartPolicyAvailable());

  mailbox.publish(patterned(false));
  CHECK(!mailbox.isUserPresent());
  CHECK(!mailbox.baselineReady());
  CHECK(mailbox.stableWeightKg() == 0.0f);
  CHECK(mailbox.platformModel() == PlatformModel::BASE);
  CHECK(!mailbox.configurationValid());
  CHECK(mailbox.measurementHealth() == MeasurementHealthState::FAULT);
}

static void laserAvailableAgeAtReadTime() {
  MeasurementFactsMailbox mailbox;
  MeasurementFactsSnapshot facts = patterned(true);
  facts.sampleAtMs = 1000;
  facts.sampleFreshnessLimitMs = 500;
  mailbox.publish(facts);
  g_fakeNowMs = 1000;
  CHECK(mailbox.laserAvailable());
  g_fakeNowMs = 1500;  // exactly at the limit: still fresh, as the live getter
  CHECK(mailbox.laserAvailable());
  g_fakeNowMs = 1501;  // ages out without a new publication
  CHECK(!mailbox.laserAvailable());

  facts.laserAvailableIgnoringAge = false;
  facts.sampleAtMs = 1501;
  mailbox.publish(facts);
  CHECK(!mailbox.laserAvailable());
}

static void publishWaitsForStateMachineLock() {
  StateMachineLock lock;
  lock.create();
  MeasurementFactsMailbox mailbox;
  mailbox.bindLock(&lock);
  std::atomic<bool> published{false};
  std::thread producer;
  {
    const StateMachineLock::Guard guard(lock);
    producer = std::thread([&] {
      mailbox.publish(patterned(true));
      published = true;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(!published.load());
    CHECK(!mailbox.isUserPresent());
  }
  producer.join();
  CHECK(published.load());
  const StateMachineLock::Guard guard(lock);
  CHECK(mailbox.isUserPresent());
}

static void readerNeverMixesPublications() {
  StateMachineLock lock;
  lock.create();
  MeasurementFactsMailbox mailbox;
  mailbox.bindLock(&lock);
  // Start from a patterned publication: the defaults are not a pattern.
  mailbox.publish(patterned(false));
  std::atomic<bool> stop{false};
  std::thread producer([&] {
    bool flag = false;
    while (!stop.load()) {
      mailbox.publish(patterned(flag));
      flag = !flag;
    }
  });
  int mixed = 0;
  for (int i = 0; i < 200000; ++i) {
    const StateMachineLock::Guard guard(lock);
    const bool present = mailbox.isUserPresent();
    const bool consistent =
        mailbox.baselineReady() == present &&
        (mailbox.stableWeightKg() == 61.5f) == present &&
        (mailbox.platformModel() == PlatformModel::PLUS) == present &&
        mailbox.laserInstalled() == present &&
        mailbox.configurationValid() == present &&
        mailbox.startConfigurationComplete() == present &&
        (mailbox.measurementHealth() == MeasurementHealthState::READY) == present &&
        mailbox.protectedStartPolicyAvailable() == present;
    if (!consistent) ++mixed;
  }
  stop = true;
  producer.join();
  ++g_checks;
  if (mixed != 0) {
    ++g_failures;
    std::printf("FAIL reader saw %d mixed publications\n", mixed);
  }
}

int main() {
  roundTrip();
  laserAvailableAgeAtReadTime();
  publishWaitsForStateMachineLock();
  readerNeverMixesPublications();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
