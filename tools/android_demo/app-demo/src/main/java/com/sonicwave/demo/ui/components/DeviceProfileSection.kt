package com.sonicwave.demo.ui.components

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.rememberScrollState
import androidx.compose.material3.Button
import androidx.compose.material3.Card
import androidx.compose.material3.FilterChip
import androidx.compose.material3.FilterChipDefaults
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import com.sonicwave.demo.R
import com.sonicwave.demo.EmptyDistanceStatusUi
import com.sonicwave.demo.needsDeviceRuntimeRead
import com.sonicwave.demo.canResetPlatformModel
import com.sonicwave.demo.canEditDeviceEmpty
import com.sonicwave.demo.canRebuildEmptyRecord
import com.sonicwave.demo.needsEmptyRead
import com.sonicwave.demo.sensorRecordNeedsRepair
import com.sonicwave.protocol.SensorRecordState
import com.sonicwave.demo.canSelectPlatformModel
import com.sonicwave.sdk.DeviceReadStatus
import com.sonicwave.sdk.DeviceField
import com.sonicwave.protocol.StoredModel
import com.sonicwave.demo.canRetryDeviceModelRead
import com.sonicwave.demo.canWriteSelectedPlatformModel
import com.sonicwave.demo.canWriteSelectedSensorProfile
import com.sonicwave.demo.UiState
import com.sonicwave.demo.WriteModelFeedbackKind
import com.sonicwave.demo.WeightModelStatusUi
import com.sonicwave.protocol.DeviceState
import com.sonicwave.protocol.PlatformModel
import com.sonicwave.protocol.ProtocolMode
import com.sonicwave.protocol.SensorProfile
import java.util.Locale

@Composable
fun DeviceProfileSection(
    uiState: UiState,
    onPlatformModelSelected: (PlatformModel) -> Unit,
    onWriteDeviceConfig: () -> Unit,
    onRetryDeviceModelRead: () -> Unit,
    onResetDeviceModel: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val notAvailable = stringResource(R.string.common_not_available)
    val info = uiState.maintenance
    val reportedActive = info.records
    val activeModel = if (reportedActive == null) uiState.confirmedPlatformModel else reportedActive.active.platformModel
    val currentModel = activeModel?.let(::modelLabel) ?: notAvailable
    val currentDeviceLabel = if (uiState.isConnected) {
        val firmware = info.firmware.displayValue().removePrefix("SW-ESP32-")
        val namespace = info.namespace.value ?: stringResource(R.string.device_namespace_status, info.namespace.displayValue())
        "$currentModel $firmware-${info.security.displayValue()} $namespace"
    } else currentModel
    var confirmReset by rememberSaveable(uiState.isConnected, uiState.connectedDeviceName) { mutableStateOf(false) }
    val selectedChipColors = FilterChipDefaults.filterChipColors(
        selectedContainerColor = MaterialTheme.colorScheme.primary,
        selectedLabelColor = MaterialTheme.colorScheme.onPrimary,
        selectedLeadingIconColor = MaterialTheme.colorScheme.onPrimary,
        selectedTrailingIconColor = MaterialTheme.colorScheme.onPrimary,
    )

    Card(modifier = modifier.fillMaxWidth()) {
        Column(
            modifier = Modifier.padding(12.dp),
            verticalArrangement = Arrangement.spacedBy(10.dp),
        ) {
            Text(stringResource(R.string.section_device_profile), style = MaterialTheme.typography.titleMedium)

            Text(
                text = stringResource(R.string.device_profile_current_device, currentDeviceLabel),
                style = MaterialTheme.typography.bodyMedium,
                fontWeight = FontWeight.SemiBold,
            )

            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .horizontalScroll(rememberScrollState()),
                horizontalArrangement = Arrangement.spacedBy(4.dp),
            ) {
                Text(
                    text = stringResource(R.string.device_profile_select_model),
                    modifier = Modifier.padding(top = 12.dp),
                    fontWeight = FontWeight.SemiBold,
                )
                listOf(
                    PlatformModel.BASE,
                    PlatformModel.PLUS,
                    PlatformModel.PRO,
                    PlatformModel.ULTRA,
                ).forEach { model ->
                    val selectable = model == PlatformModel.BASE || model == PlatformModel.PLUS
                    FilterChip(
                        selected = uiState.selectedPlatformModel == model,
                        onClick = { onPlatformModelSelected(model) },
                        enabled = selectable && uiState.canSelectPlatformModel(),
                        colors = selectedChipColors,
                        label = { Text(modelLabel(model)) },
                    )
                }
            }

            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Button(
                    onClick = onWriteDeviceConfig,
                    enabled = uiState.canWriteSelectedPlatformModel(),
                ) {
                    Text(
                        if (uiState.isDeviceConfigWritePending) {
                            stringResource(R.string.device_profile_write_pending)
                        } else {
                            stringResource(R.string.device_profile_write)
                        },
                    )
                }

                if (info.repairSupported) {
                    OutlinedButton(onClick = { confirmReset = true }, enabled = uiState.canResetPlatformModel()) {
                        Text(stringResource(R.string.device_reset_model))
                    }
                }
            }
            if (confirmReset && uiState.canResetPlatformModel()) {
                AlertDialog(
                    onDismissRequest = { confirmReset = false },
                    title = { Text(stringResource(R.string.device_reset_model)) },
                    text = { Text(stringResource(R.string.device_reset_model_prompt)) },
                    confirmButton = {
                        TextButton(onClick = { confirmReset = false; onResetDeviceModel() }) {
                            Text(stringResource(R.string.device_reset_model))
                        }
                    },
                    dismissButton = {
                        TextButton(onClick = { confirmReset = false }) { Text(stringResource(R.string.action_cancel)) }
                    },
                )
            }

            val canRetry = uiState.canRetryDeviceModelRead()
            val hint = uiState.modelSettingsHintResource()
            val status = uiState.modelWriteError ?: if (hint != null) stringResource(hint) else uiState.deviceConfigStatus
            status?.let {
                Text(
                    text = it,
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }
            if (uiState.isConnected && !info.reading) {
                val records = info.records
                val detail = when {
                    records != null -> stringResource(R.string.device_model_records, records.active.displayValue(),
                        records.legacy.displayValue(), records.slot0.displayValue(), records.slot1.displayValue())
                    info.recordStatus == DeviceReadStatus.UNSUPPORTED -> stringResource(R.string.device_records_unsupported)
                    info.recordStatus == DeviceReadStatus.FAILED -> stringResource(R.string.device_records_failed)
                    else -> null
                }
                detail?.let { Text(it, style = MaterialTheme.typography.bodySmall) }
            }
            if (canRetry) {
                TextButton(onClick = onRetryDeviceModelRead) {
                    val label = if (uiState.needsEmptyRead()) R.string.empty_record_retry
                        else if (uiState.needsDeviceRuntimeRead()) R.string.device_model_retry_state
                        else R.string.device_model_retry_read
                    Text(stringResource(label))
                }
            }
        }
    }
}

@Composable
private fun DeviceField.displayValue(): String = value ?: stringResource(when (status) {
    DeviceReadStatus.READING -> R.string.device_field_reading
    DeviceReadStatus.UNSUPPORTED -> R.string.device_field_unsupported
    else -> R.string.device_field_failed
})

@Composable
private fun StoredModel.displayValue(): String = when (this) {
    StoredModel.BASE -> modelLabel(PlatformModel.BASE)
    StoredModel.PLUS -> modelLabel(PlatformModel.PLUS)
    StoredModel.ABSENT -> stringResource(R.string.device_record_absent)
    StoredModel.INVALID -> stringResource(R.string.device_record_invalid)
    StoredModel.READ_FAILED -> stringResource(R.string.device_field_failed)
}

/** Exactly one status line is shown. Device errors take precedence over waiting text. */
internal fun UiState.modelSettingsHintResource(): Int? {
    if (!isConnected || modelReadRetryAvailable || isDeviceConfigWritePending) return null
    if (confirmedPlatformModel == null) {
        return if (deviceConfigStatus == null) R.string.device_model_reading else null
    }
    if (deviceState == DeviceState.UNKNOWN && !profileRuntimeRefreshPending) {
        return R.string.device_model_state_unknown
    }
    if (selectedPlatformModel == confirmedPlatformModel) return null
    return when {
        deviceState == DeviceState.FAULT_STOP -> R.string.device_model_fault
        waveOutputActive || deviceState == DeviceState.RUNNING -> R.string.device_model_running
        else -> null
    }
}

@Composable
fun SensorProfileSection(
    uiState: UiState,
    onSensorProfileSelected: (SensorProfile) -> Unit,
    onWriteSensorProfile: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val current = uiState.deviceSensorProfile
    val storedIssue = when {
        uiState.maintenance.records?.laserState == SensorRecordState.INVALID -> stringResource(R.string.device_record_invalid)
        uiState.sensorRecordNeedsRepair() -> stringResource(R.string.device_field_failed)
        else -> null
    }
    val selectedChipColors = FilterChipDefaults.filterChipColors(
        selectedContainerColor = MaterialTheme.colorScheme.primary,
        selectedLabelColor = MaterialTheme.colorScheme.onPrimary,
        selectedLeadingIconColor = MaterialTheme.colorScheme.onPrimary,
        selectedTrailingIconColor = MaterialTheme.colorScheme.onPrimary,
    )
    Card(modifier = modifier.fillMaxWidth()) {
        Column(
            modifier = Modifier.padding(12.dp),
            verticalArrangement = Arrangement.spacedBy(10.dp),
        ) {
            Text(stringResource(R.string.section_sensor_profile), style = MaterialTheme.typography.titleMedium)
            Text(
                stringResource(R.string.sensor_profile_current, storedIssue ?: sensorProfileLabel(current)),
                fontWeight = FontWeight.SemiBold,
            )
            Row(
                modifier = Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()),
                horizontalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                listOf(SensorProfile.NONE, SensorProfile.J100_485, SensorProfile.CYD3S1612_IIC)
                    .forEach { profile ->
                        FilterChip(
                            selected = uiState.selectedSensorProfile == profile,
                            onClick = { onSensorProfileSelected(profile) },
                            enabled = uiState.deviceConfigVerified && uiState.selectedPlatformModel == PlatformModel.PLUS &&
                                !uiState.isDeviceConfigWritePending && !uiState.modelReadRetryAvailable,
                            colors = selectedChipColors,
                            label = { Text(sensorProfileLabel(profile)) },
                        )
                    }
            }
            Button(
                onClick = onWriteSensorProfile,
                enabled = uiState.canWriteSelectedSensorProfile(),
            ) {
                Text(
                    if (uiState.isDeviceConfigWritePending) {
                        stringResource(R.string.device_profile_write_pending)
                    } else {
                        stringResource(R.string.sensor_profile_write)
                    },
                )
            }
            Text(
                text = when {
                    storedIssue != null -> stringResource(R.string.sensor_profile_repair)
                    current == SensorProfile.NONE -> stringResource(R.string.sensor_profile_not_selected)
                    uiState.streamSubscriptionConfirmed && uiState.profileDistanceReady ->
                        stringResource(R.string.sensor_profile_distance_ready)
                    uiState.profileDistanceFault -> stringResource(R.string.sensor_profile_distance_fault)
                    else -> stringResource(R.string.sensor_profile_distance_pending)
                },
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
        }
    }
}

@Composable
fun EmptyDistanceSection(
    uiState: UiState,
    onSetEmptyDistance: (() -> Unit)? = null,
    onClearEmptyDistance: (() -> Unit)? = null,
    modifier: Modifier = Modifier,
) {
    var pendingAction by rememberSaveable { mutableStateOf<EmptyDistanceAction?>(null) }
    val emptyState = uiState.emptyDistance
    val verifiedDistance = emptyState.confirmedDistanceMm.takeIf { uiState.deviceConfigVerified }
    val liveDistance = uiState.distance?.takeIf {
        uiState.profileDistanceReady && uiState.streamSubscriptionConfirmed &&
            uiState.distanceValid && it.isFinite() && it > 0f
    }
    val hasDeviceCommand = onSetEmptyDistance != null && onClearEmptyDistance != null
    val canEdit = hasDeviceCommand && uiState.canEditDeviceEmpty()
    val emptyLabel = when {
        verifiedDistance != null -> String.format(Locale.US, "%.2f mm", verifiedDistance)
        uiState.deviceConfigVerified && uiState.deviceSensorProfile == SensorProfile.NONE ->
            stringResource(R.string.sensor_profile_not_selected)
        emptyState.status == EmptyDistanceStatusUi.INVALID_RECORD -> stringResource(R.string.device_record_invalid)
        emptyState.status == EmptyDistanceStatusUi.UNSUPPORTED -> stringResource(R.string.device_field_unsupported)
        emptyState.status in setOf(EmptyDistanceStatusUi.READ_FAILED, EmptyDistanceStatusUi.INVALID,
            EmptyDistanceStatusUi.READBACK_MISMATCH) -> stringResource(R.string.device_field_failed)
        uiState.deviceEmptyRevision == null || emptyState.status == EmptyDistanceStatusUi.PENDING ->
            stringResource(R.string.device_field_reading)
        else -> stringResource(R.string.empty_distance_unset)
    }

    Card(modifier = modifier.fillMaxWidth()) {
        Column(
            modifier = Modifier.padding(12.dp),
            verticalArrangement = Arrangement.spacedBy(10.dp),
        ) {
            Text(
                text = stringResource(R.string.section_empty_distance),
                style = MaterialTheme.typography.titleMedium,
            )
            Text(
                text = stringResource(
                    R.string.empty_distance_value,
                    emptyLabel,
                ),
                fontWeight = FontWeight.SemiBold,
            )
            Text(
                text = stringResource(
                    R.string.empty_distance_live_value,
                    liveDistance?.let { String.format(Locale.US, "%.2f mm", it) }
                        ?: stringResource(R.string.common_not_available),
                ),
            )
            if (emptyState.status != EmptyDistanceStatusUi.NOT_SET) {
                Text(
                    text = stringResource(
                        when (emptyState.status) {
                            EmptyDistanceStatusUi.READ_FAILED -> R.string.device_field_failed
                            EmptyDistanceStatusUi.INVALID_RECORD -> R.string.empty_record_rebuild_hint
                            EmptyDistanceStatusUi.UNSUPPORTED -> R.string.device_field_unsupported
                            EmptyDistanceStatusUi.NOT_SET -> R.string.empty_distance_status_unset
                            EmptyDistanceStatusUi.PENDING -> R.string.empty_distance_status_pending
                            EmptyDistanceStatusUi.SET -> R.string.empty_distance_status_set
                            EmptyDistanceStatusUi.INVALID -> R.string.empty_distance_status_invalid
                            EmptyDistanceStatusUi.READBACK_MISMATCH -> R.string.empty_distance_status_mismatch
                        },
                    ),
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                Button(
                    onClick = { pendingAction = EmptyDistanceAction.SET },
                    enabled = canEdit && uiState.profileDistanceReady && liveDistance != null,
                ) {
                    Text(stringResource(R.string.empty_distance_set))
                }
                OutlinedButton(
                    onClick = { pendingAction = EmptyDistanceAction.CLEAR },
                    enabled = canEdit && (verifiedDistance != null || uiState.canRebuildEmptyRecord()),
                ) {
                    Text(stringResource(R.string.empty_distance_clear))
                }
            }
            if (!uiState.deviceConfigVerified && !uiState.modelReadRetryAvailable) {
                Text(
                    text = stringResource(R.string.device_profile_waiting_for_device),
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            } else if (uiState.deviceConfigVerified && uiState.deviceEmptyRevision == null && emptyState.status == EmptyDistanceStatusUi.NOT_SET) {
                Text(
                    text = stringResource(R.string.empty_distance_waiting_for_readback),
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }
        }
    }

    pendingAction?.let { action ->
        AlertDialog(
            onDismissRequest = { pendingAction = null },
            title = {
                Text(
                    stringResource(
                        if (action == EmptyDistanceAction.SET) {
                            R.string.empty_distance_set_confirm_title
                        } else {
                            R.string.empty_distance_clear_confirm_title
                        },
                    ),
                )
            },
            text = {
                Text(
                    if (action == EmptyDistanceAction.SET) {
                        stringResource(R.string.empty_distance_set_confirm_message)
                    } else {
                        stringResource(R.string.empty_distance_clear_confirm_message)
                    },
                )
            },
            confirmButton = {
                TextButton(
                    onClick = {
                        pendingAction = null
                        if (action == EmptyDistanceAction.SET) onSetEmptyDistance?.invoke()
                        else onClearEmptyDistance?.invoke()
                    },
                    enabled = canEdit && (
                        if (action == EmptyDistanceAction.SET) {
                            uiState.profileDistanceReady && liveDistance != null
                        } else {
                            verifiedDistance != null
                        }
                    ),
                ) {
                    Text(stringResource(R.string.action_write_to_device))
                }
            },
            dismissButton = {
                TextButton(onClick = { pendingAction = null }) {
                    Text(stringResource(R.string.action_cancel))
                }
            },
        )
    }
}

private enum class EmptyDistanceAction { SET, CLEAR }

private fun modelLabel(model: PlatformModel): String {
    return when (model) {
        PlatformModel.BASE -> "Base"
        PlatformModel.PLUS -> "Plus"
        PlatformModel.PRO -> "Pro"
        PlatformModel.ULTRA -> "Ultra"
    }
}

@Composable
private fun sensorProfileLabel(profile: SensorProfile?): String = when (profile) {
    SensorProfile.NONE -> stringResource(R.string.sensor_profile_none)
    SensorProfile.J100_485 -> stringResource(R.string.sensor_profile_j100)
    SensorProfile.CYD3S1612_IIC -> stringResource(R.string.sensor_profile_cyd)
    null -> stringResource(R.string.common_not_available)
}
