#pragma once

#include "ota/FirmwareOtaTypes.h"

// What leaving an OTA state through `ota_abort` or an internal failure must
// undo. Pure decision layer: FirmwareOtaManager executes the effect with the
// ESP-IDF OTA APIs. The invariant it protects is "FAILED means the device
// keeps booting the version that is running now".
enum class FirmwareOtaAbortEffect : uint8_t {
  // IDLE: nothing to undo; `ota_abort` only reports the current state.
  STATUS_ONLY,
  // PREPARED / RECEIVING / VERIFYING: release the write handle with
  // esp_ota_abort(); the boot selection was never changed.
  ABORT_UPDATE_HANDLE,
  // READY_TO_REBOOT: the boot selection already points at the new image;
  // point it back at the running image before reporting FAILED.
  RESTORE_BOOT_PARTITION,
  // REBOOTING / FAILED: nothing left to undo (FAILED was cleaned up when it
  // was entered; a failed restore is retried by the next ota_begin).
  NO_SIDE_EFFECT,
};

namespace FirmwareOtaAbortPolicy {

// Detail strings of the `ota_error` frame when the restore did not succeed.
constexpr const char* kAbortRestoreFailedDetail = "abort_restore_failed";
constexpr const char* kBeginRestoreFailedDetail = "begin_boot_restore_failed";

FirmwareOtaAbortEffect effectForState(FirmwareOtaState state);
const char* effectName(FirmwareOtaAbortEffect effect);

// Maps the `reason` field of `ota_abort`. Known reasons keep their code; a
// missing or unknown reason is reported as APP_ABORT so the device never
// claims the user cancelled when the APP did not say so.
FirmwareOtaError reasonFromWire(const char* reason);

// The code reported after a READY_TO_REBOOT failure: the requested code only
// if the boot selection is back on the running image; otherwise an explicit
// BOOT_SWITCH_FAILED, because the next power cycle would boot the new image.
FirmwareOtaError reportedErrorAfterRestore(FirmwareOtaError requested, bool bootRestored);

// esp_ota_set_boot_partition() writes a fresh otadata entry in state NEW, which
// would put the running image back under first-boot monitoring and, if that
// self-check failed, roll back into the aborted image. The running image was
// already accepted when it booted (esp_ota_begin refuses while it is
// PENDING_VERIFY), so its VALID state is re-confirmed after a restore.
bool shouldReconfirmRunningImage(bool runningImagePendingVerify);

}  // namespace FirmwareOtaAbortPolicy
