package com.sonicwave.demo

import com.sonicwave.demo.ui.components.modelSettingsHintResource
import com.sonicwave.protocol.DeviceState
import com.sonicwave.protocol.Event
import com.sonicwave.protocol.PlatformModel
import com.sonicwave.protocol.ProtocolMode
import com.sonicwave.protocol.SensorProfile
import com.sonicwave.protocol.SafetyEffect
import com.sonicwave.protocol.WaveState
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFalse
import kotlin.test.assertTrue

class DemoStartReadyRegressionTest {
    @Test
    fun modelMutationsWaitForProfileAndEmptyDistanceTransactions() {
        val ready = UiState()
        assertFalse(ready.calibrationModelMutationBlocked())
        assertTrue(ready.copy(profileRuntimeRefreshPending = true).calibrationModelMutationBlocked())
        assertTrue(ready.copy(isDeviceConfigWritePending = true).calibrationModelMutationBlocked())
        assertTrue(ready.copy(emptyDistance = EmptyDistanceState(status = EmptyDistanceStatusUi.PENDING))
            .calibrationModelMutationBlocked())
        assertTrue(ready.copy(emptyModelReadbackPending = true).calibrationModelMutationBlocked())
        assertTrue(ready.copy(weightModel = WeightModelState(status = WeightModelStatusUi.PENDING))
            .calibrationModelMutationBlocked())
    }

    @Test
    fun lifecycleRefreshUsesFalseSnapshotFromEsp32() {
        assertEquals(
            expected = false,
            actual = resolveSnapshotStartReady(
                currentStartReady = true,
                snapshotStartReady = false,
                mergeContext = SnapshotStartReadyMergeContext.CONTROL_LIFECYCLE_REFRESH,
            ),
        )
    }

    @Test
    fun authoritativeFalseSnapshotStillClearsKnownReady() {
        assertEquals(
            expected = false,
            actual = resolveSnapshotStartReady(
                currentStartReady = true,
                snapshotStartReady = false,
                mergeContext = SnapshotStartReadyMergeContext.AUTHORITATIVE,
            ),
        )
    }

    @Test
    fun trueSnapshotStillWinsDuringLifecycleRefresh() {
        assertEquals(
            expected = true,
            actual = resolveSnapshotStartReady(
                currentStartReady = false,
                snapshotStartReady = true,
                mergeContext = SnapshotStartReadyMergeContext.CONTROL_LIFECYCLE_REFRESH,
            ),
        )
    }

    @Test
    fun nullSnapshotKeepsCurrentValue() {
        assertEquals(
            expected = true,
            actual = resolveSnapshotStartReady(
                currentStartReady = true,
                snapshotStartReady = null,
                mergeContext = SnapshotStartReadyMergeContext.CONTROL_LIFECYCLE_REFRESH,
            ),
        )
    }

    @Test
    fun lifecycleRefreshDoesNotInventReadyWhenCurrentTruthIsNotReady() {
        assertEquals(
            expected = false,
            actual = resolveSnapshotStartReady(
                currentStartReady = false,
                snapshotStartReady = false,
                mergeContext = SnapshotStartReadyMergeContext.CONTROL_LIFECYCLE_REFRESH,
            ),
        )
    }

    @Test
    fun plusStartButtonUsesAuthoritativeDeviceReadyTruth() {
        val state = UiState(
            isConnected = true,
            devicePlatformModel = PlatformModel.PLUS,
            deviceLaserInstalled = true,
            deviceDegradedStartAvailable = false,
            deviceStartReady = true,
            stableWeight = null,
            stableWeightActive = false,
        )

        assertTrue(state.canStartWave())
    }

    @Test
    fun profileWriteAndPostWriteSnapshotBothBlockOldStartReady() {
        val ready = UiState(
            isConnected = true,
            devicePlatformModel = PlatformModel.PLUS,
            deviceStartReady = true,
        )
        assertTrue(ready.canStartWave())
        assertFalse(ready.copy(isDeviceConfigWritePending = true).canStartWave())
        assertFalse(ready.copy(profileRuntimeRefreshPending = true).canStartWave())
        assertTrue(ready.copy(profileRuntimeRefreshPending = false).canStartWave())
    }

    @Test
    fun baseStartButtonUsesEsp32ReadyTruthWithoutStableWeight() {
        val state = UiState(
            isConnected = true,
            devicePlatformModel = PlatformModel.BASE,
            deviceLaserInstalled = false,
            deviceStartReady = false,
            stableWeight = null,
            stableWeightActive = false,
        )

        assertFalse(state.canStartWave())
        assertTrue(isLaserlessStartProfile(state))
    }

    @Test
    fun plusWithoutLaserStillRequiresEsp32ReadyTruth() {
        val state = UiState(
            isConnected = true,
            devicePlatformModel = PlatformModel.PLUS,
            deviceLaserInstalled = false,
            deviceDegradedStartAvailable = true,
            deviceStartReady = false,
            stableWeight = null,
            stableWeightActive = false,
        )

        assertFalse(state.canStartWave())
        assertFalse(isLaserlessStartProfile(state))
        assertTrue(isPlusDegradedDeliveryProfile(state))
    }

    @Test
    fun plusDegradedDeliveryProfileTreatsFormalMeasurementPlaneAsOptional() {
        val state = UiState(
            isConnected = true,
            devicePlatformModel = PlatformModel.PLUS,
            deviceLaserInstalled = true,
            deviceDegradedStartAvailable = true,
            deviceDegradedStartEnabled = false,
        )

        assertTrue(isPlusDegradedDeliveryProfile(state))
        assertTrue(formalMeasurementPlaneIsOptionalForCurrentDeliverySubset(state))
    }

    @Test
    fun fullMeasurementPlusProfileStillExpectsFormalMeasurementPlane() {
        val state = UiState(
            isConnected = true,
            devicePlatformModel = PlatformModel.PLUS,
            deviceLaserInstalled = true,
            deviceDegradedStartAvailable = false,
            deviceDegradedStartEnabled = false,
        )

        assertFalse(isPlusDegradedDeliveryProfile(state))
        assertFalse(formalMeasurementPlaneIsOptionalForCurrentDeliverySubset(state))
    }

    @Test
    fun deliverySubsetProfilesDoNotTrackTestSessionAutomation() {
        val base = UiState(
            isConnected = true,
            devicePlatformModel = PlatformModel.BASE,
            deviceLaserInstalled = false,
        )
        val plusDegraded = UiState(
            isConnected = true,
            devicePlatformModel = PlatformModel.PLUS,
            deviceLaserInstalled = true,
            deviceDegradedStartAvailable = true,
        )
        val fullMeasurementPlus = UiState(
            isConnected = true,
            devicePlatformModel = PlatformModel.PLUS,
            deviceLaserInstalled = true,
            deviceDegradedStartAvailable = false,
            deviceDegradedStartEnabled = false,
        )

        assertFalse(shouldTrackTestSessionAutomation(base))
        assertFalse(shouldTrackTestSessionAutomation(plusDegraded))
        assertTrue(shouldTrackTestSessionAutomation(fullMeasurementPlus))
    }

    @Test
    fun plusStartButtonBecomesReadyWithStableWeightAndRecoveredStartReady() {
        val state = UiState(
            isConnected = true,
            devicePlatformModel = PlatformModel.PLUS,
            deviceLaserInstalled = true,
            deviceDegradedStartAvailable = false,
            deviceStartReady = true,
            deviceBaselineReady = true,
            stableWeight = 68.4f,
            stableWeightActive = true,
        )

        assertTrue(state.canStartWave())
    }

    @Test
    fun startButtonStaysBlockedUntilEsp32ConfirmsDegradedStart() {
        val state = UiState(
            isConnected = true,
            devicePlatformModel = PlatformModel.PLUS,
            deviceLaserInstalled = true,
            deviceDegradedStartAvailable = true,
            deviceDegradedStartEnabled = false,
            stableWeight = null,
            stableWeightActive = false,
            deviceStartReady = false,
            deviceBaselineReady = false,
        )

        assertFalse(state.canStartWave())
    }

    @Test
    fun degradedFieldsCannotOverrideEsp32ReadyTruth() {
        val state = UiState(
            isConnected = true,
            devicePlatformModel = PlatformModel.PLUS,
            deviceDegradedStartAvailable = true,
            deviceDegradedStartEnabled = false,
            deviceStartReady = true,
        )

        assertTrue(state.canStartWave())
    }

    @Test
    fun localFaultProjectionCannotOverrideEsp32ReadyTruth() {
        val state = UiState(
            isConnected = true,
            deviceStartReady = true,
            faultStatus = FaultStatusUi(severity = FaultSeverityUi.BLOCKING),
            deviceReasonCode = "USER_LEFT_PLATFORM",
        )

        assertTrue(state.canStartWave())
    }

    @Test
    fun plusLaserFaultNotificationFiresOnEntryOnly() {
        assertTrue(
            shouldNotifyPlusLaserUnavailable(
                previousModel = PlatformModel.BASE,
                previousLaserAvailable = false,
                nextModel = PlatformModel.PLUS,
                nextLaserAvailable = false,
            ),
        )
        assertFalse(
            shouldNotifyPlusLaserUnavailable(
                previousModel = PlatformModel.PLUS,
                previousLaserAvailable = false,
                nextModel = PlatformModel.PLUS,
                nextLaserAvailable = false,
            ),
        )
        assertTrue(
            shouldNotifyPlusLaserUnavailable(
                previousModel = PlatformModel.PLUS,
                previousLaserAvailable = true,
                nextModel = PlatformModel.PLUS,
                nextLaserAvailable = false,
            ),
        )
    }

    @Test
    fun modelCanBeChangedInBothDirectionsOnEitherProtocol() {
        for (legacy in listOf(true, false)) {
            val base = UiState(
                isConnected = true,
                protocolMode = ProtocolMode.PRIMARY,
                deviceIdentity = if (legacy) null else "device-1",
                legacyModelConfirmed = legacy,
                deviceConfigVerified = !legacy,
                confirmedPlatformModel = PlatformModel.BASE,
                selectedPlatformModel = PlatformModel.PLUS,
                deviceState = DeviceState.IDLE,
            )
            assertTrue(base.canWriteSelectedPlatformModel())
            assertTrue(base.copy(
                confirmedPlatformModel = PlatformModel.PLUS,
                selectedPlatformModel = PlatformModel.BASE,
                deviceState = DeviceState.ARMED,
            ).canWriteSelectedPlatformModel())
            assertFalse(base.copy(selectedPlatformModel = PlatformModel.BASE).canWriteSelectedPlatformModel())
            assertFalse(base.copy(selectedPlatformModel = PlatformModel.PRO).canWriteSelectedPlatformModel())
            assertFalse(base.copy(confirmedPlatformModel = null).canWriteSelectedPlatformModel())
            assertFalse(base.copy(isConnected = false).canWriteSelectedPlatformModel())
            assertFalse(base.copy(modelReadRetryAvailable = true).canWriteSelectedPlatformModel())
            assertFalse(base.copy(isDeviceConfigWritePending = true).canWriteSelectedPlatformModel())
            assertFalse(base.copy(profileRuntimeRefreshPending = true).canWriteSelectedPlatformModel())
            assertFalse(base.copy(isFallStopSyncInProgress = true).canWriteSelectedPlatformModel())
            assertFalse(base.copy(isLeaveProtectionSyncInProgress = true).canWriteSelectedPlatformModel())
            assertFalse(base.copy(isWaveStartPending = true).canWriteSelectedPlatformModel())
            assertFalse(base.copy(isWaveStopPending = true).canWriteSelectedPlatformModel())
            assertFalse(base.copy(waveOutputActive = true).canWriteSelectedPlatformModel())
            for (busy in listOf(DeviceState.RUNNING, DeviceState.FAULT_STOP, DeviceState.UNKNOWN)) {
                assertFalse(base.copy(deviceState = busy).canWriteSelectedPlatformModel())
            }
        }
    }

    @Test
    fun retryIsAvailableForTimedOutModelOrMissingOperatingState() {
        val connected = UiState(isConnected = true)
        assertFalse(connected.canRetryDeviceModelRead())
        assertEquals(R.string.device_model_reading, connected.modelSettingsHintResource())
        val timeout = connected.copy(modelReadRetryAvailable = true, deviceConfigStatus = "型号读取超时")
        assertEquals(null, timeout.modelSettingsHintResource())
        assertTrue(timeout.canRetryDeviceModelRead())
        val missingState = connected.copy(confirmedPlatformModel = PlatformModel.BASE, deviceState = DeviceState.UNKNOWN)
        assertTrue(missingState.canRetryDeviceModelRead())
        assertEquals(R.string.device_model_state_unknown, missingState.modelSettingsHintResource())
        assertTrue(missingState.copy(profileRuntimeRefreshPending = true, modelReadRetryAvailable = true)
            .canRetryDeviceModelRead())
        val idleBase = missingState.copy(deviceState = DeviceState.IDLE)
        assertFalse(idleBase.canRetryDeviceModelRead())
        val plusWithoutLaserStatus = idleBase.copy(confirmedPlatformModel = PlatformModel.PLUS)
        assertTrue(plusWithoutLaserStatus.canRetryDeviceModelRead())
        assertFalse(plusWithoutLaserStatus.copy(deviceLaserAvailable = false).canRetryDeviceModelRead())
        assertFalse(missingState.copy(isDeviceConfigWritePending = true).canRetryDeviceModelRead())
        assertFalse(missingState.copy(profileRuntimeRefreshPending = true).canRetryDeviceModelRead())
        assertFalse(timeout.copy(isConnected = false).canRetryDeviceModelRead())
    }

    @Test
    fun unknownProtectionStateOffersExplicitChoiceWithoutAssumingDefaultOn() {
        val legacyPlus = UiState(
            isConnected = true, protocolMode = ProtocolMode.PRIMARY,
            legacyModelConfirmed = true, confirmedPlatformModel = PlatformModel.PLUS,
            deviceLaserAvailable = true, leaveProtectionSupported = true,
        )
        assertTrue(legacyPlus.canEditProtectionControls())
        assertEquals(null, legacyPlus.knownFallStopEnabled)
        assertEquals(null, legacyPlus.knownLeaveProtectionEnabled)
        for (actual in listOf(false, true)) {
            val reported = legacyPlus.copy(
                fallStopStateKnown = true, fallStopEnabled = actual,
                leaveProtectionStateKnown = true, leaveProtectionEnabled = actual,
            )
            assertEquals(actual, reported.knownFallStopEnabled)
            assertEquals(actual, reported.knownLeaveProtectionEnabled)
        }
    }

    @Test
    fun plusSettingsFollowTheConfirmedDeviceAndAvailableHardware() {
        val plus = UiState(
            isConnected = true,
            protocolMode = ProtocolMode.PRIMARY,
            confirmedPlatformModel = PlatformModel.PLUS,
            selectedPlatformModel = PlatformModel.PLUS,
            deviceSensorProfile = SensorProfile.NONE,
            selectedSensorProfile = SensorProfile.J100_485,
            deviceState = DeviceState.IDLE,
            deviceIdentity = "device-1",
            deviceConfigVerified = true,
            deviceLaserAvailable = true,
        )
        val legacy = plus.copy(deviceIdentity = null, deviceConfigVerified = false, legacyModelConfirmed = true)
        assertTrue(plus.canWriteSelectedSensorProfile())
        assertFalse(plus.copy(selectedPlatformModel = PlatformModel.BASE).canWriteSelectedSensorProfile())
        assertFalse(plus.copy(selectedSensorProfile = SensorProfile.NONE).canWriteSelectedSensorProfile())
        assertFalse(legacy.canWriteSelectedSensorProfile())
        for (state in listOf(plus, legacy)) {
            val pending = state.copy(selectedPlatformModel = PlatformModel.BASE, isDeviceConfigWritePending = true)
            assertTrue(pending.shouldShowPlusConfigurationCards())
            assertFalse(pending.canWriteSelectedSensorProfile())
            assertFalse(pending.canEditProtectionControls())
            assertTrue(state.canEditProtectionControls())
            assertFalse(state.copy(isFallStopSyncInProgress = true).canEditProtectionControls())
            assertFalse(state.copy(isLeaveProtectionSyncInProgress = true).canEditProtectionControls())
            assertFalse(state.copy(deviceLaserAvailable = null).canEditProtectionControls())
            assertFalse(state.copy(deviceLaserAvailable = false).canEditProtectionControls())
            assertFalse(state.copy(confirmedPlatformModel = PlatformModel.BASE).canEditProtectionControls())
            assertFalse(state.copy(confirmedPlatformModel = PlatformModel.BASE).shouldShowPlusConfigurationCards())
            assertFalse(state.copy(isConnected = false).shouldShowPlusConfigurationCards())
        }
        val awaiting = plus.copy(devicePlatformModel = PlatformModel.PLUS, confirmedPlatformModel = null)
        assertFalse(awaiting.shouldShowPlusConfigurationCards())
        assertFalse(awaiting.canEditProtectionControls())
        assertTrue(plus.copy(deviceConfigVerified = false, isDeviceConfigWritePending = true)
            .shouldShowPlusConfigurationCards())
    }

    @Test
    fun authoritativeSnapshotClearsWaveOutputWhenDeviceLeavesRunning() {
        assertFalse(
            resolveAuthoritativeWaveOutput(
                currentWaveOutputActive = true,
                authoritativeTopState = DeviceState.IDLE,
                authoritativeWaveOutputActive = null,
            ),
        )
    }

    @Test
    fun explicitSnapshotWaveOutputStillWinsWhenPresent() {
        assertTrue(
            resolveAuthoritativeWaveOutput(
                currentWaveOutputActive = false,
                authoritativeTopState = DeviceState.IDLE,
                authoritativeWaveOutputActive = true,
            ),
        )
    }

    @Test
    fun abnormalStopSafetyIsTreatedAsWaveStopped() {
        val event = Event.Safety(
            reason = "FALL_SUSPECTED",
            code = 101,
            effect = SafetyEffect.ABNORMAL_STOP,
            state = DeviceState.RUNNING,
            wave = WaveState.UNKNOWN,
            extras = emptyMap(),
            raw = "EVT:SAFETY",
        )

        assertTrue(shouldTreatSafetyAsWaveStopped(event))
    }

    @Test
    fun observedUnknownDoesNotOverwriteKnownPrimaryProtocol() {
        assertEquals(
            expected = ProtocolMode.PRIMARY,
            actual = mergeProtocolMode(
                currentMode = ProtocolMode.PRIMARY,
                observedMode = ProtocolMode.UNKNOWN,
            ),
        )
    }

    @Test
    fun snapshotRefreshFallbackStillRunsWhileProtocolIsUnknown() {
        assertTrue(shouldAttemptPrimarySnapshotRefresh(ProtocolMode.UNKNOWN))
        assertFalse(shouldAttemptPrimarySnapshotRefresh(ProtocolMode.LEGACY))
    }

    @Test
    fun optimisticStopStateReturnsArmedWhenRestartConditionsStillHold() {
        assertEquals(
            expected = DeviceState.ARMED,
            actual = resolveOptimisticStopState(
                deviceStartReady = true,
                deviceBaselineReady = true,
                stableWeightActive = true,
                stableWeight = 68.4f,
            ),
        )
    }

    @Test
    fun optimisticStopStateReturnsIdleWhenReadyConditionsAreMissing() {
        assertEquals(
            expected = DeviceState.IDLE,
            actual = resolveOptimisticStopState(
                deviceStartReady = true,
                deviceBaselineReady = false,
                stableWeightActive = true,
                stableWeight = 68.4f,
            ),
        )
    }
}
