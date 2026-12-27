package io.github.ankidesk.feature.devices

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.Composable
import androidx.compose.runtime.key
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.unit.dp
import io.github.ankidesk.domain.device.Device
import io.github.ankidesk.domain.device.DevicePlatform
import io.github.ankidesk.ui.designsystem.AnkiButton
import io.github.ankidesk.ui.designsystem.AnkiButtonVariant
import io.github.ankidesk.ui.designsystem.AnkiCard
import io.github.ankidesk.ui.designsystem.AnkiIcon
import io.github.ankidesk.ui.designsystem.AnkiIconButton
import io.github.ankidesk.ui.designsystem.AnkiIconType
import io.github.ankidesk.ui.designsystem.AnkiText
import io.github.ankidesk.ui.designsystem.AnkiTheme

private val STATUS_DOT_SIZE = 8.dp
private val PLATFORM_AVATAR_SIZE = 34.dp
private val PLATFORM_AVATAR_RADIUS = 9.dp

internal fun platformIcon(platform: DevicePlatform): AnkiIconType =
    when (platform) {
        DevicePlatform.Windows -> AnkiIconType.Windows
        DevicePlatform.MacOs -> AnkiIconType.MacOs
        DevicePlatform.Android -> AnkiIconType.Android
        DevicePlatform.Ios -> AnkiIconType.Ios
        DevicePlatform.Linux -> AnkiIconType.Display
    }

@OptIn(ExperimentalLayoutApi::class)
@Composable
internal fun DeviceListTools(state: DevicesUiState, strings: DevicesStrings, onIntent: (DevicesIntent) -> Unit) {
    Row(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalAlignment = Alignment.CenterVertically) {
        AnkiIconButton(
            icon = AnkiIconType.Refresh,
            contentDescription = if (state.loading) strings.text("刷新中…", "Refreshing…") else strings.refresh,
            onClick = { onIntent(DevicesIntent.Refresh) },
            enabled = !state.loading,
        )
        AnkiIconButton(
            icon = AnkiIconType.List,
            contentDescription = strings.listMode,
            onClick = { onIntent(DevicesIntent.SetViewMode(DevicesViewMode.List)) },
            selected = state.viewMode == DevicesViewMode.List,
        )
        AnkiIconButton(
            icon = AnkiIconType.Grid,
            contentDescription = strings.cardsMode,
            onClick = { onIntent(DevicesIntent.SetViewMode(DevicesViewMode.Cards)) },
            selected = state.viewMode == DevicesViewMode.Cards,
        )
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
internal fun DeviceCollectionPane(
    state: DevicesUiState,
    strings: DevicesStrings,
    onSelect: (String) -> Unit,
    onIntent: (DevicesIntent) -> Unit,
    modifier: Modifier = Modifier,
    onQuickConnect: ((Device) -> Unit)? = null,
) {
    val hosting = state.hostStatus.hostingEnabled || state.hostStatus.activeSessionId != null
    Column(
        modifier = modifier.verticalScroll(rememberScrollState()),
        verticalArrangement = Arrangement.spacedBy(AnkiTheme.dimens.spaceMedium),
    ) {
        PageError(state.issue, strings)
        if (state.devices.isEmpty()) {
            AnkiCard(modifier = Modifier.fillMaxWidth()) {
                Column(verticalArrangement = Arrangement.spacedBy(AnkiTheme.dimens.space)) {
                    AnkiText(
                        if (state.loading) strings.text("正在查找设备…", "Finding your devices…") else strings.emptyTitle,
                        style = AnkiTheme.typography.label,
                    )
                    AnkiText(strings.emptySubtitle, color = AnkiTheme.colors.textSecondary)
                }
            }
        } else {
            FlowRow(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(AnkiTheme.dimens.spaceMedium),
                verticalArrangement = Arrangement.spacedBy(AnkiTheme.dimens.spaceMedium),
            ) {
                state.devices.forEach { device ->
                    key(device.id) {
                        val canConnect = !hosting && device.online && device.id != state.currentDeviceId && device.platform.canBeControlled
                        val quickConnect =
                            if (canConnect && onQuickConnect != null) {
                                { onQuickConnect(device) }
                            } else {
                                null
                            }
                        val width = if (state.viewMode == DevicesViewMode.Cards) Modifier.widthIn(min = 180.dp, max = 260.dp) else Modifier
                        DeviceItemCard(
                            device = device,
                            state = state,
                            strings = strings,
                            onIntent = onIntent,
                            onClick = { onSelect(device.id) },
                            onQuickConnect = quickConnect,
                            modifier = width.fillMaxWidth(),
                        )
                    }
                }
            }
        }
    }
}

@Composable
private fun DeviceItemCard(
    device: Device,
    state: DevicesUiState,
    onIntent: (DevicesIntent) -> Unit,
    strings: DevicesStrings,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    onQuickConnect: (() -> Unit)? = null,
) {
    val shape = RoundedCornerShape(AnkiTheme.dimens.radius)
    val isSelected = device.id == state.selectedDeviceId
    val borderColor = if (isSelected) AnkiTheme.colors.primary else AnkiTheme.colors.border
    AnkiCard(
        modifier =
            modifier
                .border(if (isSelected) 2.dp else 1.dp, borderColor, shape)
                .clip(shape)
                .clickable(onClick = onClick),
    ) {
        Column(verticalArrangement = Arrangement.spacedBy(AnkiTheme.dimens.space)) {
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                PlatformAvatar(device.platform, device.online)
                DeviceTitle(device, state, strings, onIntent, Modifier.weight(1f))
            }
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                DeviceBadges(device, device.id == state.currentDeviceId, strings, Modifier.weight(1f))
                if (onQuickConnect != null) {
                    AnkiButton(
                        text = strings.text("连接", "Connect"),
                        onClick = onQuickConnect,
                        variant = AnkiButtonVariant.Primary,
                        icon = AnkiIconType.Connect,
                    )
                }
            }
        }
    }
}

@Composable
internal fun PlatformAvatar(platform: DevicePlatform, online: Boolean) {
    val avatarShape = RoundedCornerShape(PLATFORM_AVATAR_RADIUS)
    val colors = AnkiTheme.colors
    Box(Modifier.size(PLATFORM_AVATAR_SIZE)) {
        Box(
            Modifier
                .size(PLATFORM_AVATAR_SIZE)
                .clip(avatarShape)
                .background(if (online) colors.accentTint else colors.surfaceInput)
                .border(1.dp, if (online) colors.accentBorder else colors.border, avatarShape),
            contentAlignment = Alignment.Center,
        ) {
            AnkiIcon(
                platformIcon(platform),
                tint = if (online) colors.primary else colors.textSecondary,
                size = 18.dp,
            )
        }
        Box(
            Modifier
                .align(Alignment.BottomEnd)
                .size(STATUS_DOT_SIZE)
                .clip(CircleShape)
                .background(if (online) colors.success else colors.textSecondary)
                .border(1.dp, colors.surface, CircleShape),
        )
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun DeviceBadges(device: Device, isCurrent: Boolean, strings: DevicesStrings, modifier: Modifier) {
    FlowRow(modifier, horizontalArrangement = Arrangement.spacedBy(6.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
        DeviceBadge(platformLabel(device.platform), false)
        DeviceBadge(if (device.online) strings.online else strings.offline, device.online)
        if (isCurrent) DeviceBadge(strings.thisDevice, true)
    }
}

@Composable
private fun DeviceBadge(text: String, highlighted: Boolean) {
    AnkiText(
        text,
        Modifier.clip(RoundedCornerShape(8.dp)).background(AnkiTheme.colors.background).padding(horizontal = 8.dp, vertical = 4.dp),
        style = AnkiTheme.typography.label,
        color = if (highlighted) AnkiTheme.colors.primary else AnkiTheme.colors.textSecondary,
    )
}
