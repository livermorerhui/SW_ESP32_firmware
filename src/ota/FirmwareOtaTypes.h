#pragma once

#include <stdint.h>

// Pure OTA vocabulary shared by FirmwareOtaManager, its policies and host
// tests. This header must stay free of Arduino / ESP-IDF includes so the
// decision layer can be compiled and tested on the host.

enum class FirmwareOtaState : uint8_t {
  IDLE,
  PREPARED,
  RECEIVING,
  VERIFYING,
  READY_TO_REBOOT,
  REBOOTING,
  FAILED,
};

// Only the names from firmwareOtaErrorCodeName() go on the wire; the numeric
// values are internal and may be reordered.
enum class FirmwareOtaError : uint8_t {
  NONE,
  BUSY_RUNNING,
  UNSUPPORTED_BOARD,
  IMAGE_TOO_LARGE,
  INVALID_METADATA,
  INVALID_STATE,
  SEQ_MISMATCH,
  OFFSET_MISMATCH,
  WRITE_FAILED,
  VERIFY_FAILED,
  ANTI_ROLLBACK_BLOCKED,
  BOOT_SWITCH_FAILED,
  BLE_DISCONNECTED,
  USER_CANCEL,
  // The APP aborted the session after an APP-side failure (timeout, local
  // GATT error, ...), not because the user pressed cancel.
  APP_ABORT,
  UNSUPPORTED_COMMAND,
  UNSUPPORTED_TRANSFER_MODE,
  GATT_BUSY,
  RX_QUEUE_FULL,
  SEQ_DUPLICATE_UNSUPPORTED,
  WINDOW_TIMEOUT,
  WINDOW_OVERFLOW,
  VERSION_CONFIRM_FAILED,
  MANIFEST_SIGNATURE_INVALID,
  MANIFEST_EXPIRED,
  ROLLBACK_CONFIRM_FAILED,
  INTERNAL_ERROR,
};

const char* firmwareOtaStateName(FirmwareOtaState state);
const char* firmwareOtaErrorCodeName(FirmwareOtaError error);
