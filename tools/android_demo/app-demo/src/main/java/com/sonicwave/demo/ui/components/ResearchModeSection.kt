package com.sonicwave.demo.ui.components

import androidx.annotation.StringRes
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.ButtonDefaults
import androidx.compose.material3.Card
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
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
import com.sonicwave.demo.ResearchModeBlocker
import com.sonicwave.demo.ResearchModeStatus
import com.sonicwave.demo.UiState
import com.sonicwave.demo.researchMode

/**
 * Shown under the tab row on every page while the device reports any
 * protection disabled, so nobody starts the wave without noticing.
 */
@Composable
fun ResearchModeBanner(
    uiState: UiState,
    onRestoreProtection: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val mode = uiState.researchMode()
    if (!mode.protectionReduced) return
    Row(
        modifier = modifier
            .fillMaxWidth()
            .background(MaterialTheme.colorScheme.errorContainer)
            .padding(horizontal = 12.dp, vertical = 4.dp),
        horizontalArrangement = Arrangement.spacedBy(8.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text(
            text = stringResource(
                if (mode.status == ResearchModeStatus.ON) {
                    R.string.research_mode_banner_on
                } else {
                    R.string.research_mode_banner_partial
                },
            ),
            modifier = Modifier.weight(1f),
            style = MaterialTheme.typography.bodySmall,
            fontWeight = FontWeight.Bold,
            color = MaterialTheme.colorScheme.onErrorContainer,
        )
        TextButton(onClick = onRestoreProtection, enabled = mode.canToggle) {
            Text(stringResource(R.string.research_mode_action_restore))
        }
    }
}

@Composable
fun ResearchModeSection(
    uiState: UiState,
    onSetResearchMode: (Boolean) -> Unit,
    modifier: Modifier = Modifier,
) {
    val mode = uiState.researchMode()
    var showEnterConfirm by rememberSaveable { mutableStateOf(false) }

    Card(modifier = modifier.fillMaxWidth()) {
        Column(
            modifier = Modifier.padding(12.dp),
            verticalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            Text(stringResource(R.string.section_research_mode), fontWeight = FontWeight.Bold)
            Text(
                text = stringResource(R.string.research_mode_status, stringResource(mode.status.labelRes())),
                color = if (mode.protectionReduced) {
                    MaterialTheme.colorScheme.error
                } else {
                    MaterialTheme.colorScheme.onSurface
                },
            )
            Text(
                text = stringResource(R.string.research_mode_hint),
                style = MaterialTheme.typography.bodySmall,
                color = MaterialTheme.colorScheme.onSurfaceVariant,
            )
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                when (mode.status) {
                    ResearchModeStatus.ON -> OutlinedButton(
                        onClick = { onSetResearchMode(false) },
                        enabled = mode.canToggle,
                        modifier = Modifier.weight(1f),
                    ) { Text(stringResource(R.string.research_mode_action_exit)) }

                    ResearchModeStatus.PARTIAL -> {
                        OutlinedButton(
                            onClick = { showEnterConfirm = true },
                            enabled = mode.canToggle,
                            modifier = Modifier.weight(1f),
                        ) { Text(stringResource(R.string.research_mode_action_complete)) }
                        Button(
                            onClick = { onSetResearchMode(false) },
                            enabled = mode.canToggle,
                            modifier = Modifier.weight(1f),
                        ) { Text(stringResource(R.string.research_mode_action_restore)) }
                    }

                    ResearchModeStatus.OFF,
                    ResearchModeStatus.SWITCHING,
                    ResearchModeStatus.UNAVAILABLE -> Button(
                        onClick = { showEnterConfirm = true },
                        enabled = mode.canToggle && mode.status == ResearchModeStatus.OFF,
                        modifier = Modifier.weight(1f),
                    ) { Text(stringResource(R.string.research_mode_action_enter)) }
                }
            }
            mode.blocker.reasonRes()?.let { reason ->
                Text(
                    text = stringResource(reason),
                    style = MaterialTheme.typography.bodySmall,
                    color = MaterialTheme.colorScheme.onSurfaceVariant,
                )
            }
            uiState.researchModeFeedback?.let { feedback ->
                Text(text = feedback, style = MaterialTheme.typography.bodySmall)
            }
        }
    }

    if (showEnterConfirm) {
        AlertDialog(
            onDismissRequest = { showEnterConfirm = false },
            title = { Text(stringResource(R.string.research_mode_confirm_title)) },
            text = { Text(stringResource(R.string.research_mode_confirm_message)) },
            confirmButton = {
                TextButton(
                    onClick = {
                        showEnterConfirm = false
                        onSetResearchMode(true)
                    },
                    colors = ButtonDefaults.textButtonColors(
                        contentColor = MaterialTheme.colorScheme.error,
                    ),
                ) { Text(stringResource(R.string.research_mode_confirm_enter)) }
            },
            dismissButton = {
                TextButton(onClick = { showEnterConfirm = false }) {
                    Text(stringResource(R.string.action_cancel))
                }
            },
        )
    }
}

@StringRes
private fun ResearchModeStatus.labelRes(): Int = when (this) {
    ResearchModeStatus.UNAVAILABLE -> R.string.research_mode_status_unavailable
    ResearchModeStatus.OFF -> R.string.research_mode_status_off
    ResearchModeStatus.SWITCHING -> R.string.research_mode_status_switching
    ResearchModeStatus.PARTIAL -> R.string.research_mode_status_partial
    ResearchModeStatus.ON -> R.string.research_mode_status_on
}

@StringRes
private fun ResearchModeBlocker.reasonRes(): Int? = when (this) {
    ResearchModeBlocker.NONE -> null
    ResearchModeBlocker.DISCONNECTED -> R.string.research_mode_blocker_disconnected
    ResearchModeBlocker.NOT_PLUS -> R.string.research_mode_blocker_not_plus
    ResearchModeBlocker.STATE_UNKNOWN -> R.string.research_mode_blocker_state_unknown
    ResearchModeBlocker.LASER_UNKNOWN -> R.string.protection_laser_unknown
    ResearchModeBlocker.LASER_UNAVAILABLE -> R.string.protection_laser_unavailable
    ResearchModeBlocker.LEAVE_PROTECTION_UNSUPPORTED -> R.string.research_mode_blocker_leave_unsupported
    ResearchModeBlocker.WAVE_ACTIVE -> R.string.research_mode_blocker_wave_active
    ResearchModeBlocker.BUSY -> R.string.research_mode_blocker_busy
}
