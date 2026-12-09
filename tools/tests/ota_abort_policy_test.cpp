// Host test for the pure OTA abort policy (no Arduino / ESP-IDF).
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "ota/FirmwareOtaAbortPolicy.h"
#include "ota/FirmwareOtaTypes.h"

namespace {

int checks = 0;

void expect(bool condition, const char* what) {
  ++checks;
  if (!condition) {
    std::fprintf(stderr, "FAILED: %s\n", what);
    std::exit(1);
  }
}

void expectEffect(FirmwareOtaState state, FirmwareOtaAbortEffect expected, const char* what) {
  expect(FirmwareOtaAbortPolicy::effectForState(state) == expected, what);
}

void testEffectPerState() {
  expectEffect(FirmwareOtaState::IDLE, FirmwareOtaAbortEffect::STATUS_ONLY, "IDLE -> status only");
  expectEffect(FirmwareOtaState::PREPARED, FirmwareOtaAbortEffect::ABORT_UPDATE_HANDLE, "PREPARED -> esp_ota_abort");
  expectEffect(FirmwareOtaState::RECEIVING, FirmwareOtaAbortEffect::ABORT_UPDATE_HANDLE, "RECEIVING -> esp_ota_abort");
  expectEffect(FirmwareOtaState::VERIFYING, FirmwareOtaAbortEffect::ABORT_UPDATE_HANDLE, "VERIFYING -> esp_ota_abort");
  expectEffect(FirmwareOtaState::READY_TO_REBOOT, FirmwareOtaAbortEffect::RESTORE_BOOT_PARTITION,
      "READY_TO_REBOOT -> restore boot partition");
  expectEffect(FirmwareOtaState::REBOOTING, FirmwareOtaAbortEffect::NO_SIDE_EFFECT, "REBOOTING -> no side effect");
  expectEffect(FirmwareOtaState::FAILED, FirmwareOtaAbortEffect::NO_SIDE_EFFECT, "FAILED -> no side effect");

  expect(std::strcmp(FirmwareOtaAbortPolicy::effectName(FirmwareOtaAbortEffect::RESTORE_BOOT_PARTITION),
             "restore_boot_partition") == 0,
      "effect name for logs");
}

void testReasonMapping() {
  using FirmwareOtaAbortPolicy::reasonFromWire;
  expect(reasonFromWire("USER_CANCEL") == FirmwareOtaError::USER_CANCEL, "USER_CANCEL keeps USER_CANCEL");
  expect(reasonFromWire("BLE_DISCONNECTED") == FirmwareOtaError::BLE_DISCONNECTED, "BLE_DISCONNECTED kept");
  expect(reasonFromWire("APP_ABORT") == FirmwareOtaError::APP_ABORT, "APP_ABORT parsed");
  expect(reasonFromWire("SOMETHING_NEW") == FirmwareOtaError::APP_ABORT, "unknown reason -> APP_ABORT");
  expect(reasonFromWire("user_cancel") == FirmwareOtaError::APP_ABORT, "reason match is exact");
  expect(reasonFromWire("") == FirmwareOtaError::APP_ABORT, "missing reason -> APP_ABORT");
  expect(reasonFromWire(nullptr) == FirmwareOtaError::APP_ABORT, "null reason -> APP_ABORT");
}

void testReportedErrorAfterRestore() {
  using FirmwareOtaAbortPolicy::reportedErrorAfterRestore;
  expect(reportedErrorAfterRestore(FirmwareOtaError::USER_CANCEL, true) == FirmwareOtaError::USER_CANCEL,
      "restored -> requested code");
  expect(reportedErrorAfterRestore(FirmwareOtaError::APP_ABORT, true) == FirmwareOtaError::APP_ABORT,
      "restored APP_ABORT -> APP_ABORT");
  expect(reportedErrorAfterRestore(FirmwareOtaError::USER_CANCEL, false) == FirmwareOtaError::BOOT_SWITCH_FAILED,
      "restore failed -> BOOT_SWITCH_FAILED, never a clean cancel");
  expect(reportedErrorAfterRestore(FirmwareOtaError::BLE_DISCONNECTED, false) == FirmwareOtaError::BOOT_SWITCH_FAILED,
      "restore failed after disconnect -> BOOT_SWITCH_FAILED");
  expect(std::strcmp(FirmwareOtaAbortPolicy::kAbortRestoreFailedDetail, "abort_restore_failed") == 0,
      "restore failure detail");
}

void testReconfirmRunningImage() {
  expect(FirmwareOtaAbortPolicy::shouldReconfirmRunningImage(false), "accepted running image is re-confirmed");
  expect(!FirmwareOtaAbortPolicy::shouldReconfirmRunningImage(true),
      "pending-verify running image keeps its own self-check");
}

void testWireNames() {
  expect(std::strcmp(firmwareOtaErrorCodeName(FirmwareOtaError::APP_ABORT), "APP_ABORT") == 0, "APP_ABORT name");
  expect(std::strcmp(firmwareOtaErrorCodeName(FirmwareOtaError::USER_CANCEL), "USER_CANCEL") == 0, "USER_CANCEL name");
  expect(std::strcmp(firmwareOtaErrorCodeName(FirmwareOtaError::BOOT_SWITCH_FAILED), "BOOT_SWITCH_FAILED") == 0,
      "BOOT_SWITCH_FAILED name");
  expect(std::strcmp(firmwareOtaStateName(FirmwareOtaState::READY_TO_REBOOT), "READY_TO_REBOOT") == 0,
      "READY_TO_REBOOT name");
}

}  // namespace

int main() {
  testEffectPerState();
  testReasonMapping();
  testReportedErrorAfterRestore();
  testReconfirmRunningImage();
  testWireNames();
  std::printf("ota abort policy tests passed (%d checks)\n", checks);
  return 0;
}
