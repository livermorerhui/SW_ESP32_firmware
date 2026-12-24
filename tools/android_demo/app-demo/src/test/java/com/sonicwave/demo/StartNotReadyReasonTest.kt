package com.sonicwave.demo

import com.sonicwave.protocol.DeviceState
import com.sonicwave.protocol.PlatformModel
import com.sonicwave.protocol.SensorProfile
import kotlin.test.Test
import kotlin.test.assertContentEquals
import kotlin.test.assertEquals
import kotlin.test.assertNull

class StartNotReadyReasonTest {
    private fun plusNotReady(sensor: SensorProfile = SensorProfile.J100_485) = UiState(
        isConnected = true,
        confirmedPlatformModel = PlatformModel.PLUS,
        deviceSensorProfile = sensor,
        deviceLaserAvailable = true,
        deviceStartReady = false,
        deviceState = DeviceState.IDLE,
        fallStopStateKnown = true,
        leaveProtectionStateKnown = true,
        emptyDistance = EmptyDistanceState(status = EmptyDistanceStatusUi.SET),
    )

    @Test
    fun noReasonWhenTheButtonIsNotBlockedByReadiness() {
        assertNull(plusNotReady().copy(isConnected = false).startNotReady())
        assertNull(plusNotReady().copy(deviceStartReady = true).startNotReady())
        assertNull(plusNotReady().copy(waveOutputActive = true).startNotReady())
    }

    @Test
    fun pendingProfileWriteIsReportedFirst() {
        val state = plusNotReady().copy(isDeviceConfigWritePending = true, deviceState = DeviceState.FAULT_STOP)
        assertEquals(StartNotReadyReason.CONFIG_PENDING, state.startNotReady()?.reason)
    }

    @Test
    fun faultStopShowsChineseLabelWithRawCode() {
        val result = plusNotReady().copy(
            deviceState = DeviceState.FAULT_STOP,
            faultStatus = FaultStatusUi(code = 101, label = "疑似摔倒", codeName = "FALL_SUSPECTED"),
        ).startNotReady()

        assertEquals(StartNotReadyReason.FAULT_LOCKED, result?.reason)
        assertContentEquals(arrayOf<Any>("疑似摔倒", "FALL_SUSPECTED"), result?.formatArgs)
    }

    @Test
    fun deviceReasonCodeIsTranslatedAndKept() {
        val result = plusNotReady().copy(deviceReasonCode = "USER_LEFT_PLATFORM").startNotReady()

        assertEquals(StartNotReadyReason.DEVICE_REASON, result?.reason)
        assertContentEquals(arrayOf<Any>("用户离开平台", "USER_LEFT_PLATFORM"), result?.formatArgs)
    }

    @Test
    fun cydWithProtectionOnPointsAtResearchMode() {
        val result = plusNotReady(SensorProfile.CYD3S1612_IIC).startNotReady()
        assertEquals(StartNotReadyReason.SENSOR_PROTECTION_UNVALIDATED, result?.reason)
    }

    @Test
    fun j100WithoutEmptyDistanceAsksForIt() {
        val result = plusNotReady().copy(emptyDistance = EmptyDistanceState()).startNotReady()
        assertEquals(StartNotReadyReason.EMPTY_DISTANCE_MISSING, result?.reason)
    }

    @Test
    fun configuredJ100WaitsForAStableUser() {
        assertEquals(StartNotReadyReason.WAIT_STABLE, plusNotReady().startNotReady()?.reason)
    }

    @Test
    fun unknownLaserStateIsSaidPlainly() {
        val result = plusNotReady().copy(deviceLaserAvailable = null).startNotReady()
        assertEquals(StartNotReadyReason.LASER_UNKNOWN, result?.reason)
    }

    @Test
    fun researchModeNotReadyIsNotBlamedOnProtection() {
        // Both protections are off, so the firmware no longer needs a baseline.
        // If it still reports not ready, the Demo has no fact to explain it.
        val result = plusNotReady(SensorProfile.CYD3S1612_IIC).copy(
            fallStopEnabled = false,
            leaveProtectionEnabled = false,
        ).startNotReady()
        assertEquals(StartNotReadyReason.UNKNOWN, result?.reason)
    }

    @Test
    fun baseAndUnavailableLaserFallBackToUnknown() {
        assertEquals(
            StartNotReadyReason.UNKNOWN,
            plusNotReady().copy(confirmedPlatformModel = PlatformModel.BASE).startNotReady()?.reason,
        )
        assertEquals(
            StartNotReadyReason.UNKNOWN,
            plusNotReady().copy(deviceLaserAvailable = false).startNotReady()?.reason,
        )
    }
}
