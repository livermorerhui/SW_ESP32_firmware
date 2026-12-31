package com.sonicwave.demo

import com.sonicwave.protocol.DeviceState
import com.sonicwave.protocol.Event
import com.sonicwave.protocol.PlatformModel
import com.sonicwave.protocol.SensorProfile
import com.sonicwave.protocol.StoredModel
import com.sonicwave.sdk.DeviceReadStatus
import com.sonicwave.protocol.ProtocolMode
import com.sonicwave.sdk.ModelMaintenanceState
import kotlin.test.Test
import kotlin.test.assertFalse
import kotlin.test.assertTrue

class ModelMaintenanceControlsTest {
    private val repairing = UiState(isConnected = true, deviceState = DeviceState.IDLE,
        maintenance = ModelMaintenanceState(repairSupported = true), modelReadRetryAvailable = true,
        modelSelectionMade = true, selectedPlatformModel = PlatformModel.BASE)

    @Test fun unknownModelAndFailedEmptyReadAllowExplicitRepairOnlyOnSupportedDevice() {
        val badEmpty = repairing.copy(emptyModelReadbackPending = true, emptyModelReadbackNeedsReconnect = true,
            weightModel = WeightModelState(status = WeightModelStatusUi.READ_FAILED))
        assertTrue(badEmpty.canWriteSelectedPlatformModel())
        assertTrue(badEmpty.canResetPlatformModel())
        assertFalse(badEmpty.copy(modelSelectionMade = false).canWriteSelectedPlatformModel())
        assertFalse(badEmpty.copy(maintenance = ModelMaintenanceState()).canResetPlatformModel())
        assertFalse(badEmpty.copy(emptyModelReadbackNeedsReconnect = false).canResetPlatformModel())
    }

    @Test fun confirmedValuesDisableDuplicateWritesButOneConflictingCopyCanBeRepaired() {
        val records = Event.ModelRecords(StoredModel.BASE, StoredModel.BASE, StoredModel.BASE, StoredModel.BASE, true)
        val state = repairing.copy(confirmedPlatformModel = PlatformModel.BASE,
            maintenance = repairing.maintenance.copy(records = records))
        assertFalse(state.canWriteSelectedPlatformModel())
        assertFalse(state.canResetPlatformModel())
        assertTrue(state.copy(selectedPlatformModel = PlatformModel.PLUS).canWriteSelectedPlatformModel())
        assertTrue(state.copy(maintenance = state.maintenance.copy(records = records.copy(
            slot1 = StoredModel.PLUS, synchronized = false))).canResetPlatformModel())
    }

    @Test fun unreadableRepairProtocolDoesNotTurnANewDeviceIntoALegacyWriter() {
        val schema1 = repairing.copy(protocolMode = ProtocolMode.PRIMARY,
            deviceConfigVerified = true, deviceIdentity = "this device", modelReadRetryAvailable = false,
            confirmedPlatformModel = PlatformModel.BASE, selectedPlatformModel = PlatformModel.PLUS,
            maintenance = ModelMaintenanceState(recordStatus = DeviceReadStatus.FAILED))
        assertFalse(schema1.canWriteSelectedPlatformModel())
        assertTrue(schema1.canRetryDeviceModelRead())
        assertTrue(schema1.copy(maintenance = schema1.maintenance.copy(recordStatus = DeviceReadStatus.UNSUPPORTED))
            .canWriteSelectedPlatformModel())
    }

    @Test fun formatCorruptionCanBeRebuiltWhileAnIoFailureOnlyAllowsRead() {
        val plus = repairing.copy(protocolMode = ProtocolMode.PRIMARY, deviceIdentity = "this device",
            devicePlatformModel = PlatformModel.PLUS, deviceSensorProfile = SensorProfile.J100_485,
            deviceConfigVerified = true, deviceConfigGeneration = 8L, deviceEmptyRevision = null,
            emptyModelReadbackPending = true, emptyModelReadbackNeedsReconnect = true,
            emptyDistance = EmptyDistanceState(status = EmptyDistanceStatusUi.INVALID_RECORD))
        assertTrue(plus.canEditDeviceEmpty())
        val ioError = plus.copy(emptyDistance = EmptyDistanceState(status = EmptyDistanceStatusUi.READ_FAILED))
        assertTrue(ioError.needsEmptyRead())
        assertFalse(ioError.canEditDeviceEmpty())
        assertFalse(plus.copy(deviceState = DeviceState.FAULT_STOP).canEditDeviceEmpty())
        assertFalse(plus.copy(maintenance = ModelMaintenanceState()).canEditDeviceEmpty())
    }

    @Test fun disconnectRunningFaultAndActualPendingCommandsBlockBothButtons() {
        for (state in listOf(repairing.copy(isConnected = false), repairing.copy(deviceState = DeviceState.UNKNOWN),
            repairing.copy(deviceState = DeviceState.FAULT_STOP), repairing.copy(waveOutputActive = true),
            repairing.copy(deviceState = DeviceState.RUNNING), repairing.copy(isWaveStopPending = true),
            repairing.copy(isDeviceConfigWritePending = true), repairing.copy(modelReadInProgress = true),
            repairing.copy(maintenance = repairing.maintenance.copy(reading = true)))) {
            assertFalse(state.canWriteSelectedPlatformModel())
            assertFalse(state.canResetPlatformModel())
        }
    }
}
