package com.sonicwave.demo

import com.sonicwave.protocol.PlatformModel
import com.sonicwave.protocol.ProtocolMode
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFalse
import kotlin.test.assertTrue

class ResearchModeStateTest {
    private fun plus(
        fallEnabled: Boolean = true,
        leaveEnabled: Boolean = true,
        fallKnown: Boolean = true,
        leaveKnown: Boolean = true,
    ) = UiState(
        isConnected = true,
        protocolMode = ProtocolMode.PRIMARY,
        deviceConfigVerified = true,
        deviceIdentity = "device-1",
        confirmedPlatformModel = PlatformModel.PLUS,
        deviceLaserAvailable = true,
        leaveProtectionSupported = true,
        fallStopEnabled = fallEnabled,
        fallStopStateKnown = fallKnown,
        leaveProtectionEnabled = leaveEnabled,
        leaveProtectionStateKnown = leaveKnown,
    )

    @Test
    fun bothProtectionsEnabledIsOffAndCanBeEntered() {
        val mode = plus().researchMode()
        assertEquals(ResearchModeStatus.OFF, mode.status)
        assertEquals(ResearchModeBlocker.NONE, mode.blocker)
        assertTrue(mode.canToggle)
        assertFalse(mode.protectionReduced)
    }

    @Test
    fun bothProtectionsDisabledIsOn() {
        val mode = plus(fallEnabled = false, leaveEnabled = false).researchMode()
        assertEquals(ResearchModeStatus.ON, mode.status)
        assertTrue(mode.canToggle)
        assertTrue(mode.protectionReduced)
    }

    @Test
    fun exactlyOneDisabledIsPartialAndStillWarns() {
        val fallOnly = plus(fallEnabled = false).researchMode()
        val leaveOnly = plus(leaveEnabled = false).researchMode()
        assertEquals(ResearchModeStatus.PARTIAL, fallOnly.status)
        assertEquals(ResearchModeStatus.PARTIAL, leaveOnly.status)
        assertTrue(fallOnly.protectionReduced)
        assertTrue(leaveOnly.protectionReduced)
    }

    @Test
    fun defaultSwitchValuesAreNotTrustedUntilTheDeviceReportsThem() {
        // UiState defaults both switches to "enabled"; that is a placeholder,
        // not device truth, so it must not be shown as research mode OFF.
        val mode = plus(fallKnown = false, leaveKnown = false).researchMode()
        assertEquals(ResearchModeStatus.UNAVAILABLE, mode.status)
        assertEquals(ResearchModeBlocker.STATE_UNKNOWN, mode.blocker)
        assertFalse(mode.protectionReduced)
    }

    @Test
    fun disconnectedAndBaseAreUnavailable() {
        val disconnected = plus(fallEnabled = false, leaveEnabled = false).copy(isConnected = false).researchMode()
        assertEquals(ResearchModeStatus.UNAVAILABLE, disconnected.status)
        assertEquals(ResearchModeBlocker.DISCONNECTED, disconnected.blocker)

        val base = plus().copy(confirmedPlatformModel = PlatformModel.BASE).researchMode()
        assertEquals(ResearchModeStatus.UNAVAILABLE, base.status)
        assertEquals(ResearchModeBlocker.NOT_PLUS, base.blocker)
    }

    @Test
    fun laserStateGatesTheSwitchButNotTheWarning() {
        // The firmware rejects switch writes without a laser, but switches that
        // are already off stay off, so the banner must keep showing.
        val unavailable = plus(fallEnabled = false, leaveEnabled = false)
            .copy(deviceLaserAvailable = false).researchMode()
        assertEquals(ResearchModeStatus.ON, unavailable.status)
        assertEquals(ResearchModeBlocker.LASER_UNAVAILABLE, unavailable.blocker)
        assertTrue(unavailable.protectionReduced)

        val unknown = plus().copy(deviceLaserAvailable = null).researchMode()
        assertEquals(ResearchModeBlocker.LASER_UNKNOWN, unknown.blocker)
    }

    @Test
    fun firmwareWithoutLeaveProtectionCannotEnter() {
        val mode = plus().copy(leaveProtectionSupported = false).researchMode()
        assertEquals(ResearchModeBlocker.LEAVE_PROTECTION_UNSUPPORTED, mode.blocker)
        assertFalse(mode.canToggle)
    }

    @Test
    fun waveOutputBlocksEnteringAndLeaving() {
        listOf(
            plus().copy(waveOutputActive = true),
            plus().copy(isWaveStartPending = true),
            plus(fallEnabled = false, leaveEnabled = false).copy(isWaveStopPending = true),
        ).forEach { state ->
            assertEquals(ResearchModeBlocker.WAVE_ACTIVE, state.researchMode().blocker)
        }
    }

    @Test
    fun anyInFlightSwitchWriteShowsSwitching() {
        listOf(
            plus().copy(isResearchModeSwitching = true),
            plus().copy(isFallStopSyncInProgress = true),
            plus().copy(isLeaveProtectionSyncInProgress = true),
        ).forEach { state ->
            val mode = state.researchMode()
            assertEquals(ResearchModeStatus.SWITCHING, mode.status)
            assertEquals(ResearchModeBlocker.BUSY, mode.blocker)
        }
    }

    @Test
    fun pendingProfileWriteBlocksTheSwitch() {
        val mode = plus().copy(isDeviceConfigWritePending = true).researchMode()
        assertEquals(ResearchModeStatus.OFF, mode.status)
        assertEquals(ResearchModeBlocker.BUSY, mode.blocker)
    }

    @Test
    fun streamRateCannotChangeUnderAnActiveRecording() {
        val ready = plus().copy(streamSubscriptionConfirmed = true)
        assertTrue(ready.canChangeStreamRate())
        assertFalse(ready.copy(isMotionSamplingActive = true).canChangeStreamRate())
        assertFalse(ready.copy(isRecording = true).canChangeStreamRate())
        assertFalse(ready.copy(isStreamRateChangePending = true).canChangeStreamRate())
        assertFalse(ready.copy(streamSubscriptionConfirmed = false).canChangeStreamRate())
    }
}
