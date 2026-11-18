package com.sonicwave.demo.ui.components

import androidx.annotation.StringRes
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.Card
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import com.sonicwave.demo.R
import com.sonicwave.demo.UiState
import com.sonicwave.demo.DemoAcceptanceDiagnostics
import com.sonicwave.demo.knownFallStopEnabled
import com.sonicwave.demo.knownLeaveProtectionEnabled
import com.sonicwave.demo.canEditProtectionControls

@Composable
fun FallStopProtectionSection(
    uiState: UiState,
    onToggleEnabled: (Boolean) -> Unit,
    onToggleLeaveEnabled: (Boolean) -> Unit,
    modifier: Modifier = Modifier,
) {
    var detailsExpanded by rememberSaveable { mutableStateOf(false) }
    val fallControlEnabled = uiState.canEditProtectionControls()
    val leaveControlEnabled = fallControlEnabled && uiState.leaveProtectionSupported
    LaunchedEffect(
        fallControlEnabled,
        leaveControlEnabled,
        uiState.confirmedPlatformModel,
        uiState.legacyModelConfirmed,
        uiState.deviceConfigVerified,
        uiState.deviceLaserAvailable,
    ) {
        DemoAcceptanceDiagnostics.event(
            "PROTECTION_SWITCH_PROJECTION",
            "fall_enabled" to fallControlEnabled,
            "leave_enabled" to leaveControlEnabled,
            "model" to uiState.confirmedPlatformModel?.name,
            "legacy_model_confirmed" to uiState.legacyModelConfirmed,
            "config_verified" to uiState.deviceConfigVerified,
            "laser_available" to uiState.deviceLaserAvailable,
        )
    }
    val statusText = when {
        uiState.isFallStopSyncInProgress && uiState.fallStopAckConfirmed && uiState.fallStopEnabled ->
            stringResource(R.string.value_fall_stop_protection_ack_enabled_verifying)
        uiState.isFallStopSyncInProgress && uiState.fallStopAckConfirmed ->
            stringResource(R.string.value_fall_stop_protection_ack_disabled_verifying)
        uiState.isFallStopSyncInProgress -> stringResource(R.string.value_fall_stop_protection_syncing)
        uiState.fallStopAckConfirmed && uiState.fallStopEnabled ->
            stringResource(R.string.value_fall_stop_protection_ack_enabled_unverified)
        uiState.fallStopAckConfirmed ->
            stringResource(R.string.value_fall_stop_protection_ack_disabled_unverified)
        !uiState.fallStopStateKnown -> stringResource(R.string.value_fall_stop_protection_unknown)
        uiState.fallStopEnabled -> stringResource(R.string.value_fall_stop_protection_enabled)
        else -> stringResource(R.string.value_fall_stop_protection_disabled)
    }
    val leaveStatusText = when {
        !uiState.leaveProtectionCapabilityVerified && !uiState.leaveProtectionSupported ->
            stringResource(R.string.value_leave_protection_unknown)
        !uiState.leaveProtectionSupported -> stringResource(R.string.value_leave_protection_unsupported)
        uiState.isLeaveProtectionSyncInProgress && uiState.leaveProtectionAckConfirmed && uiState.leaveProtectionEnabled ->
            stringResource(R.string.value_leave_protection_ack_enabled_verifying)
        uiState.isLeaveProtectionSyncInProgress && uiState.leaveProtectionAckConfirmed ->
            stringResource(R.string.value_leave_protection_ack_disabled_verifying)
        uiState.isLeaveProtectionSyncInProgress -> stringResource(R.string.value_leave_protection_syncing)
        uiState.leaveProtectionAckConfirmed && uiState.leaveProtectionEnabled ->
            stringResource(R.string.value_leave_protection_ack_enabled_unverified)
        uiState.leaveProtectionAckConfirmed ->
            stringResource(R.string.value_leave_protection_ack_disabled_unverified)
        !uiState.leaveProtectionStateKnown -> stringResource(R.string.value_leave_protection_unknown)
        uiState.leaveProtectionEnabled -> stringResource(R.string.value_leave_protection_enabled)
        else -> stringResource(R.string.value_leave_protection_disabled)
    }

    Card(modifier = modifier.fillMaxWidth()) {
        Column(
            modifier = Modifier.padding(12.dp),
            verticalArrangement = Arrangement.spacedBy(10.dp),
        ) {
            Text(
                text = stringResource(R.string.section_protection_switches),
                style = MaterialTheme.typography.titleMedium,
            )
            ProtectionSwitchRow(
                label = stringResource(R.string.label_fall_protection),
                checked = uiState.knownFallStopEnabled,
                unknownLabel = if (uiState.isFallStopSyncInProgress) {
                    R.string.value_fall_stop_protection_syncing
                } else {
                    R.string.protection_state_unknown
                },
                enabled = fallControlEnabled,
                onCheckedChange = onToggleEnabled,
            )
            ProtectionSwitchRow(
                label = stringResource(R.string.label_leave_protection),
                checked = uiState.knownLeaveProtectionEnabled,
                unknownLabel = when {
                    uiState.isLeaveProtectionSyncInProgress -> R.string.value_leave_protection_syncing
                    uiState.leaveProtectionCapabilityVerified && !uiState.leaveProtectionSupported ->
                        R.string.value_leave_protection_unsupported
                    else -> R.string.protection_state_unknown
                },
                enabled = leaveControlEnabled,
                onCheckedChange = onToggleLeaveEnabled,
            )
            uiState.protectionWriteFeedback?.let { feedback ->
                Text(feedback, style = MaterialTheme.typography.bodySmall)
            }
            if (!uiState.isDeviceConfigWritePending && !uiState.profileRuntimeRefreshPending &&
                !uiState.modelReadRetryAvailable && uiState.deviceLaserAvailable != true
            ) {
                Text(
                    stringResource(
                        if (uiState.deviceLaserAvailable == false) R.string.protection_laser_unavailable
                        else R.string.protection_laser_unknown,
                    ),
                    style = MaterialTheme.typography.bodySmall,
                )
            }
            TextButton(onClick = { detailsExpanded = !detailsExpanded }) {
                Text(
                    if (detailsExpanded) {
                        stringResource(R.string.action_hide_details)
                    } else {
                        stringResource(R.string.action_show_details)
                    },
                )
            }
            if (detailsExpanded) {
                Text(
                    text = stringResource(R.string.label_fall_stop_protection_status, statusText),
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
                Text(
                    text = stringResource(R.string.label_leave_protection_status, leaveStatusText),
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
                Text(
                    text = stringResource(R.string.label_fall_stop_protection_hint),
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
                Text(
                    text = stringResource(R.string.label_leave_protection_hint),
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }
        }
    }
}

@Composable
private fun ProtectionSwitchRow(
    label: String,
    checked: Boolean?,
    @StringRes unknownLabel: Int,
    enabled: Boolean,
    onCheckedChange: (Boolean) -> Unit,
) {
    Row(
        modifier = Modifier.fillMaxWidth(),
        horizontalArrangement = Arrangement.SpaceBetween,
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Column(Modifier.weight(1f)) {
            Text(label, style = MaterialTheme.typography.bodyMedium, fontWeight = FontWeight.SemiBold)
            if (checked == null) {
                Text(stringResource(unknownLabel), style = MaterialTheme.typography.bodySmall)
            }
        }
        if (checked != null) {
            Switch(checked = checked, onCheckedChange = onCheckedChange, enabled = enabled)
        } else if (enabled) {
            TextButton(onClick = { onCheckedChange(true) }) {
                Text(stringResource(R.string.protection_enable))
            }
            TextButton(onClick = { onCheckedChange(false) }) {
                Text(stringResource(R.string.protection_disable))
            }
        }
    }
}
