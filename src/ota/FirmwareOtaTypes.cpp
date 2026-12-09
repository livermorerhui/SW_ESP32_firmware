#include "ota/FirmwareOtaTypes.h"

const char* firmwareOtaStateName(FirmwareOtaState state) {
  switch (state) {
    case FirmwareOtaState::IDLE: return "IDLE";
    case FirmwareOtaState::PREPARED: return "PREPARED";
    case FirmwareOtaState::RECEIVING: return "RECEIVING";
    case FirmwareOtaState::VERIFYING: return "VERIFYING";
    case FirmwareOtaState::READY_TO_REBOOT: return "READY_TO_REBOOT";
    case FirmwareOtaState::REBOOTING: return "REBOOTING";
    case FirmwareOtaState::FAILED: return "FAILED";
  }
  return "FAILED";
}

const char* firmwareOtaErrorCodeName(FirmwareOtaError error) {
  switch (error) {
    case FirmwareOtaError::NONE: return "NONE";
    case FirmwareOtaError::BUSY_RUNNING: return "BUSY_RUNNING";
    case FirmwareOtaError::UNSUPPORTED_BOARD: return "UNSUPPORTED_BOARD";
    case FirmwareOtaError::IMAGE_TOO_LARGE: return "IMAGE_TOO_LARGE";
    case FirmwareOtaError::INVALID_METADATA: return "INVALID_METADATA";
    case FirmwareOtaError::INVALID_STATE: return "INVALID_STATE";
    case FirmwareOtaError::SEQ_MISMATCH: return "SEQ_MISMATCH";
    case FirmwareOtaError::OFFSET_MISMATCH: return "OFFSET_MISMATCH";
    case FirmwareOtaError::WRITE_FAILED: return "WRITE_FAILED";
    case FirmwareOtaError::VERIFY_FAILED: return "VERIFY_FAILED";
    case FirmwareOtaError::ANTI_ROLLBACK_BLOCKED: return "ANTI_ROLLBACK_BLOCKED";
    case FirmwareOtaError::BOOT_SWITCH_FAILED: return "BOOT_SWITCH_FAILED";
    case FirmwareOtaError::BLE_DISCONNECTED: return "BLE_DISCONNECTED";
    case FirmwareOtaError::USER_CANCEL: return "USER_CANCEL";
    case FirmwareOtaError::APP_ABORT: return "APP_ABORT";
    case FirmwareOtaError::UNSUPPORTED_COMMAND: return "UNSUPPORTED_COMMAND";
    case FirmwareOtaError::UNSUPPORTED_TRANSFER_MODE: return "UNSUPPORTED_TRANSFER_MODE";
    case FirmwareOtaError::GATT_BUSY: return "GATT_BUSY";
    case FirmwareOtaError::RX_QUEUE_FULL: return "RX_QUEUE_FULL";
    case FirmwareOtaError::SEQ_DUPLICATE_UNSUPPORTED: return "SEQ_DUPLICATE_UNSUPPORTED";
    case FirmwareOtaError::WINDOW_TIMEOUT: return "WINDOW_TIMEOUT";
    case FirmwareOtaError::WINDOW_OVERFLOW: return "WINDOW_OVERFLOW";
    case FirmwareOtaError::VERSION_CONFIRM_FAILED: return "VERSION_CONFIRM_FAILED";
    case FirmwareOtaError::MANIFEST_SIGNATURE_INVALID: return "MANIFEST_SIGNATURE_INVALID";
    case FirmwareOtaError::MANIFEST_EXPIRED: return "MANIFEST_EXPIRED";
    case FirmwareOtaError::ROLLBACK_CONFIRM_FAILED: return "ROLLBACK_CONFIRM_FAILED";
    case FirmwareOtaError::INTERNAL_ERROR: return "INTERNAL_ERROR";
  }
  return "INTERNAL_ERROR";
}
