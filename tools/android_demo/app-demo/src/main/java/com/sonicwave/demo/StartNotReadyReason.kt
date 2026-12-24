package com.sonicwave.demo

import androidx.annotation.StringRes
import com.sonicwave.protocol.DeviceState
import com.sonicwave.protocol.PlatformModel
import com.sonicwave.protocol.SensorProfile

/**
 * Explains why the ESP32 has not reported start_ready. This is display only:
 * it never changes whether the start button is enabled, which still follows
 * the device's start_ready alone.
 *
 * Only facts the Demo actually receives are used. The connect SNAPSHOT does
 * not carry user-presence, so "nobody on the platform" and "not stable yet"
 * cannot be told apart and are reported together as WAIT_STABLE.
 */
enum class StartNotReadyReason(@StringRes val messageRes: Int) {
    CONFIG_PENDING(R.string.start_not_ready_config_pending),
    FAULT_LOCKED(R.string.start_not_ready_fault_locked),
    DEVICE_REASON(R.string.start_not_ready_device_reason),
    LASER_UNKNOWN(R.string.start_not_ready_laser_unknown),
    SENSOR_PROTECTION_UNVALIDATED(R.string.start_not_ready_sensor_unvalidated),
    EMPTY_DISTANCE_MISSING(R.string.start_not_ready_empty_distance_missing),
    WAIT_STABLE(R.string.start_not_ready_wait_stable),
    UNKNOWN(R.string.start_not_ready_unknown),
}

data class StartNotReadyUi(
    val reason: StartNotReadyReason,
    /** Chinese label and raw code, only for FAULT_LOCKED and DEVICE_REASON. */
    val label: String = "",
    val code: String = "",
) {
    val formatArgs: Array<Any>
        get() = when (reason) {
            StartNotReadyReason.FAULT_LOCKED,
            StartNotReadyReason.DEVICE_REASON -> arrayOf(label, code)
            else -> emptyArray()
        }
}

/** Null unless the start button is disabled specifically because the device is not ready. */
fun UiState.startNotReady(): StartNotReadyUi? {
    if (waveStartAvailability() != WaveStartAvailabilityUi.NOT_READY) return null

    if (isDeviceConfigWritePending || profileRuntimeRefreshPending) {
        return StartNotReadyUi(StartNotReadyReason.CONFIG_PENDING)
    }
    if (deviceState == DeviceState.FAULT_STOP) {
        val code = faultStatus.codeName.takeUnless { it == "NONE" } ?: deviceReasonCode
        return StartNotReadyUi(
            reason = StartNotReadyReason.FAULT_LOCKED,
            label = if (faultStatus.codeName != "NONE") faultStatus.label else safetyReasonLabel(code),
            code = code,
        )
    }
    if (deviceReasonCode != "NONE") {
        return StartNotReadyUi(
            reason = StartNotReadyReason.DEVICE_REASON,
            label = safetyReasonLabel(deviceReasonCode),
            code = deviceReasonCode,
        )
    }
    if (confirmedPlatformModel == PlatformModel.PLUS) {
        val protectedStart = researchMode().status != ResearchModeStatus.ON
        when {
            deviceLaserAvailable == null -> return StartNotReadyUi(StartNotReadyReason.LASER_UNKNOWN)
            deviceLaserAvailable == true && protectedStart -> return StartNotReadyUi(
                when {
                    // The firmware accepts a protected start for J100 only.
                    deviceSensorProfile == SensorProfile.CYD3S1612_IIC ->
                        StartNotReadyReason.SENSOR_PROTECTION_UNVALIDATED
                    deviceSensorProfile != null && deviceSensorProfile != SensorProfile.NONE &&
                        emptyDistance.status != EmptyDistanceStatusUi.SET ->
                        StartNotReadyReason.EMPTY_DISTANCE_MISSING
                    else -> StartNotReadyReason.WAIT_STABLE
                },
            )
        }
    }
    return StartNotReadyUi(StartNotReadyReason.UNKNOWN)
}
