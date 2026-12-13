#include "ota/FirmwareOtaAbortPolicy.h"

#include <string.h>

namespace FirmwareOtaAbortPolicy {

FirmwareOtaAbortEffect effectForState(FirmwareOtaState state) {
  switch (state) {
    case FirmwareOtaState::IDLE:
      return FirmwareOtaAbortEffect::STATUS_ONLY;
    case FirmwareOtaState::PREPARED:
    case FirmwareOtaState::RECEIVING:
    case FirmwareOtaState::VERIFYING:
      return FirmwareOtaAbortEffect::ABORT_UPDATE_HANDLE;
    case FirmwareOtaState::READY_TO_REBOOT:
      return FirmwareOtaAbortEffect::RESTORE_BOOT_PARTITION;
    case FirmwareOtaState::REBOOTING:
    case FirmwareOtaState::FAILED:
      return FirmwareOtaAbortEffect::NO_SIDE_EFFECT;
  }
  return FirmwareOtaAbortEffect::NO_SIDE_EFFECT;
}

const char* effectName(FirmwareOtaAbortEffect effect) {
  switch (effect) {
    case FirmwareOtaAbortEffect::STATUS_ONLY: return "status_only";
    case FirmwareOtaAbortEffect::ABORT_UPDATE_HANDLE: return "abort_update_handle";
    case FirmwareOtaAbortEffect::RESTORE_BOOT_PARTITION: return "restore_boot_partition";
    case FirmwareOtaAbortEffect::NO_SIDE_EFFECT: return "no_side_effect";
  }
  return "no_side_effect";
}

FirmwareOtaError reasonFromWire(const char* reason) {
  if (reason == nullptr) return FirmwareOtaError::APP_ABORT;
  if (strcmp(reason, "USER_CANCEL") == 0) return FirmwareOtaError::USER_CANCEL;
  if (strcmp(reason, "BLE_DISCONNECTED") == 0) return FirmwareOtaError::BLE_DISCONNECTED;
  if (strcmp(reason, "APP_ABORT") == 0) return FirmwareOtaError::APP_ABORT;
  return FirmwareOtaError::APP_ABORT;
}

FirmwareOtaError reportedErrorAfterRestore(FirmwareOtaError requested, bool bootRestored) {
  return bootRestored ? requested : FirmwareOtaError::BOOT_SWITCH_FAILED;
}

bool shouldReconfirmRunningImage(bool runningImagePendingVerify) {
  return !runningImagePendingVerify;
}

}  // namespace FirmwareOtaAbortPolicy
