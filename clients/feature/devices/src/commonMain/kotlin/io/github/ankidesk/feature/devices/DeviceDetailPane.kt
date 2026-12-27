package io.github.ankidesk.feature.devices

import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.Composable
import androidx.compose.runtime.key
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import io.github.ankidesk.domain.device.Device
import io.github.ankidesk.ui.designsystem.AnkiButton
import io.github.ankidesk.ui.designsystem.AnkiButtonVariant
import io.github.ankidesk.ui.designsystem.AnkiCard
import io.github.ankidesk.ui.designsystem.AnkiIconType
import io.github.ankidesk.ui.designsystem.AnkiText
import io.github.ankidesk.ui.designsystem.AnkiTheme

@Composable
internal fun DeviceDetailPane(
    state: DevicesUiState,
    strings: DevicesStrings,
    onIntent: (DevicesIntent) -> Unit,
    onClose: (() -> Unit)?,
    modifier: Modifier = Modifier,
    scrollBody: Boolean = true,
    showError: Boolean = true,
) {
    val device = state.selectedDevice
    AnkiCard(modifier = modifier) {
        if (device == null) {
            AnkiText(strings.selectHint, color = AnkiTheme.colors.textSecondary)
        } else {
            Column(
                modifier = if (scrollBody) Modifier.verticalScroll(rememberScrollState()) else Modifier,
                verticalArrangement = Arrangement.spacedBy(AnkiTheme.dimens.spaceMedium),
            ) {
                if (showError) PageError(state.issue, strings)
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                    PlatformAvatar(device.platform, device.online)
                    DeviceTitle(device, state, strings, onIntent, Modifier.weight(1f), detail = true)
                }
                AnkiText(
                    listOfNotNull(
                        device.name.takeIf { device.id in state.remarks },
                        platformLabel(device.platform),
                        if (device.online) strings.online else strings.offline,
                    ).joinToString(" · "),
                    color = AnkiTheme.colors.textSecondary,
                )
                if (device.id == state.currentDeviceId) {
                    AnkiText(
                        strings.text("这是当前设备，请在「本机」中管理被控设置。", "Manage this device’s access from This device."),
                        color = AnkiTheme.colors.textSecondary,
                    )
                }
                if (!device.platform.canBeControlled) {
                    AnkiText(strings.controllerOnlyNotice, color = AnkiTheme.colors.textSecondary)
                } else if (device.id != state.currentDeviceId) {
                    DeviceConnectControls(device, state, strings, onIntent)
                }
                DetailRow(strings.lastSeenLabel, device.lastSeenAt?.toString() ?: strings.neverSeen)
                DetailRow(strings.deviceIdLabel, device.id)
                if (device.id != state.currentDeviceId) {
                    AnkiButton(
                        text = strings.revokeButton,
                        onClick = { onIntent(DevicesIntent.RevokeDevice(device.id)) },
                        modifier = Modifier.fillMaxWidth(),
                        enabled = state.busyDeviceId != device.id,
                        variant = AnkiButtonVariant.Danger,
                        icon = AnkiIconType.Trash,
                    )
                }
                if (onClose != null) {
                    AnkiButton(
                        text = strings.closeDetail,
                        onClick = onClose,
                        modifier = Modifier.fillMaxWidth(),
                        variant = AnkiButtonVariant.Secondary,
                        icon = AnkiIconType.Close,
                    )
                }
            }
        }
    }
}

@Composable
private fun DeviceConnectControls(device: Device, state: DevicesUiState, strings: DevicesStrings, onIntent: (DevicesIntent) -> Unit) {
    key(state.user.id, device.id) {
        RemoteConnectSection(
            device = device,
            forceRelay = state.forceRelay,
            strings = strings,
            hosting = state.hostStatus.hostingEnabled || state.hostStatus.activeSessionId != null,
            canRemember = state.canRememberPassword,
            hasSavedPassword = state.savedPasswordDeviceId == device.id,
            onForceRelayChange = { onIntent(DevicesIntent.SetForceRelay(it)) },
            onForgetPassword = { onIntent(DevicesIntent.SavedPassword(device.id, forget = true)) },
            onConnect = { pass, remember, kind, displays ->
                onIntent(DevicesIntent.ConnectDevice(device.id, device.name, pass, remember, kind, displays))
            },
        )
    }
}

@Composable
private fun DetailRow(label: String, value: String) {
    Column(verticalArrangement = Arrangement.spacedBy(2.dp)) {
        AnkiText(label, style = AnkiTheme.typography.label, color = AnkiTheme.colors.textSecondary)
        AnkiText(value)
    }
}
