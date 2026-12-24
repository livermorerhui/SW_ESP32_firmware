package com.sonicwave.demo

import com.sonicwave.protocol.PlatformModel

/**
 * Research mode is not an APP-owned flag. It is a projection of the two
 * protection switches the ESP32 reports, so the Demo can never disagree with
 * the device about whether protection is active.
 */
enum class ResearchModeStatus {
    /** Not a connected Plus, or the device has not reported both switches. */
    UNAVAILABLE,

    /** Both protections are enabled on the device. */
    OFF,

    /** A switch write is in flight. */
    SWITCHING,

    /** Exactly one protection is disabled. */
    PARTIAL,

    /** Both protections are disabled on the device. */
    ON,
}

/** Why the research-mode switch cannot be operated right now. */
enum class ResearchModeBlocker {
    NONE,
    DISCONNECTED,
    NOT_PLUS,
    STATE_UNKNOWN,
    LASER_UNKNOWN,
    LASER_UNAVAILABLE,
    LEAVE_PROTECTION_UNSUPPORTED,
    WAVE_ACTIVE,
    BUSY,
}

data class ResearchModeUi(
    val status: ResearchModeStatus,
    val blocker: ResearchModeBlocker,
) {
    val canToggle: Boolean
        get() = blocker == ResearchModeBlocker.NONE

    /** The banner warns whenever the device reports any protection disabled. */
    val protectionReduced: Boolean
        get() = status == ResearchModeStatus.ON || status == ResearchModeStatus.PARTIAL
}

fun UiState.researchMode(): ResearchModeUi {
    val plusConnected = isConnected && confirmedPlatformModel == PlatformModel.PLUS
    val fall = knownFallStopEnabled
    val leave = knownLeaveProtectionEnabled
    val switching = isResearchModeSwitching || isFallStopSyncInProgress || isLeaveProtectionSyncInProgress

    val status = when {
        !plusConnected -> ResearchModeStatus.UNAVAILABLE
        switching -> ResearchModeStatus.SWITCHING
        fall == null || leave == null -> ResearchModeStatus.UNAVAILABLE
        !fall && !leave -> ResearchModeStatus.ON
        fall && leave -> ResearchModeStatus.OFF
        else -> ResearchModeStatus.PARTIAL
    }

    val blocker = when {
        !isConnected -> ResearchModeBlocker.DISCONNECTED
        confirmedPlatformModel != PlatformModel.PLUS -> ResearchModeBlocker.NOT_PLUS
        switching -> ResearchModeBlocker.BUSY
        deviceLaserAvailable == null -> ResearchModeBlocker.LASER_UNKNOWN
        deviceLaserAvailable == false -> ResearchModeBlocker.LASER_UNAVAILABLE
        !leaveProtectionSupported -> ResearchModeBlocker.LEAVE_PROTECTION_UNSUPPORTED
        fall == null || leave == null -> ResearchModeBlocker.STATE_UNKNOWN
        waveOutputActive || isWaveStartPending || isWaveStopPending -> ResearchModeBlocker.WAVE_ACTIVE
        !canEditProtectionControls() -> ResearchModeBlocker.BUSY
        else -> ResearchModeBlocker.NONE
    }

    return ResearchModeUi(status = status, blocker = blocker)
}

/** Stream rates the Demo may request; both are inside the firmware's 1..20 Hz contract. */
val DEMO_STREAM_RATE_OPTIONS_HZ: List<Int> = listOf(10, 20)
const val DEMO_STREAM_RATE_DEFAULT_HZ: Int = 10

/** The sampling rate cannot change under an active recording or while a write is pending. */
fun UiState.canChangeStreamRate(): Boolean =
    isConnected && streamSubscriptionConfirmed && !isMotionSamplingActive && !isRecording &&
        !isStreamRateChangePending && !isDeviceConfigWritePending && !profileRuntimeRefreshPending
