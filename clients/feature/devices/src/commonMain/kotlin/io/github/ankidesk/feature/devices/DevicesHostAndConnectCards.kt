package io.github.ankidesk.feature.devices

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.text.input.TextFieldState
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalClipboardManager
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.unit.dp
import io.github.ankidesk.domain.device.Device
import io.github.ankidesk.domain.device.DevicePlatform
import io.github.ankidesk.domain.device.formatConnectCode
import io.github.ankidesk.domain.device.normalizeConnectCode
import io.github.ankidesk.domain.session.ConnectionPasswordKind
import io.github.ankidesk.domain.session.HostAgentStatus
import io.github.ankidesk.domain.session.MIN_HOST_PASSWORD_LENGTH
import io.github.ankidesk.domain.session.RelayStatus
import io.github.ankidesk.ui.designsystem.AnkiButton
import io.github.ankidesk.ui.designsystem.AnkiButtonVariant
import io.github.ankidesk.ui.designsystem.AnkiCard
import io.github.ankidesk.ui.designsystem.AnkiIcon
import io.github.ankidesk.ui.designsystem.AnkiIconButton
import io.github.ankidesk.ui.designsystem.AnkiIconType
import io.github.ankidesk.ui.designsystem.AnkiSwitch
import io.github.ankidesk.ui.designsystem.AnkiText
import io.github.ankidesk.ui.designsystem.AnkiTextField
import io.github.ankidesk.ui.designsystem.AnkiTheme

@Composable
internal fun ConnectByCodeCard(
    hosting: Boolean,
    strings: DevicesStrings,
    onConnect: (String, String) -> Unit,
    modifier: Modifier = Modifier,
) {
    val codeState = remember { TextFieldState() }
    val passwordState = remember { TextFieldState() }
    val normalized = normalizeConnectCode(codeState.text.toString())
    AnkiCard(modifier.fillMaxWidth()) {
        Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
            AnkiText(strings.text("通过连接码远控", "Connect with 9-digit code"), style = AnkiTheme.typography.title)
            AnkiTextField(
                codeState,
                Modifier.fillMaxWidth(),
                placeholder = strings.text("输入 9 位连接码，如 123 456 789", "Enter 9-digit code, e.g. 123 456 789"),
            )
            AnkiTextField(
                passwordState,
                Modifier.fillMaxWidth(),
                placeholder = strings.text("访问密码（对方未启用可留空）", "Access password (optional)"),
                isPassword = true,
            )
            if (hosting) {
                AnkiText(
                    strings.text("请先停止本机远程访问后再发起远控。", "Stop remote access on this device before connecting."),
                    color = AnkiTheme.colors.textSecondary,
                )
            }
            AnkiButton(
                strings.text("立即连接", "Connect now"),
                {
                    val code = normalized ?: return@AnkiButton
                    val pass = passwordState.text.toString()
                    passwordState.edit { replace(0, length, "") }
                    onConnect(code, pass)
                },
                Modifier.fillMaxWidth(),
                enabled = !hosting && normalized != null,
                variant = AnkiButtonVariant.Primary,
                icon = AnkiIconType.Connect,
            )
        }
    }
}

@Composable
internal fun LocalHostControlCard(
    hostStatus: HostAgentStatus,
    strings: DevicesStrings,
    onIntent: (DevicesIntent) -> Unit,
    onRequestScreenCapture: (() -> Unit)?,
    onOpenAccessibilitySettings: (() -> Unit)?,
    modifier: Modifier = Modifier,
    localPlatform: DevicePlatform? = null,
    currentDevice: Device? = null,
    connectCodeBusy: Boolean = false,
    saveState: HostAccessSaveState = HostAccessSaveState.Idle,
) {
    val ready = hostStatus.screenCaptureReady && hostStatus.inputReady
    Column(modifier.fillMaxWidth(), verticalArrangement = Arrangement.spacedBy(16.dp)) {
        ConnectCodeHostCard(currentDevice, connectCodeBusy, strings, onIntent)
        HostAccessSummary(hostStatus, strings, onIntent, ready)
        val android = localPlatform == DevicePlatform.Android
        val mac = localPlatform == DevicePlatform.MacOs
        HostPermissionCard(
            strings.text("屏幕画面", "Screen sharing"),
            if (hostStatus.screenCaptureReady) strings.text("已就绪", "Ready") else strings.text("需授权", "Required"),
            if (android) {
                strings.text("在系统提示中选择整个屏幕。停止共享后，下次连接需重新授权。", "Share the entire screen. Approve again after stopping sharing.")
            } else {
                strings.text(
                    "在系统设置的隐私与安全性中允许屏幕录制。如有提示，请退出并重新打开 AnkiDesk。",
                    "Allow screen recording in Privacy & Security. Quit and reopen AnkiDesk if prompted.",
                )
            },
            hostStatus.screenCaptureReady,
            if (android) strings.text("开始屏幕共享", "Share screen") else strings.hostGrantCaptureButton,
            onRequestScreenCapture,
        )
        if (hostStatus.screenCaptureReady && onRequestScreenCapture != null && !mac) {
            AnkiButton(strings.text("停止屏幕共享", "Stop sharing"), {
                onIntent(DevicesIntent.SetHostingEnabled(false))
            }, variant = AnkiButtonVariant.Secondary)
        }
        HostPermissionCard(
            strings.text("远程输入", "Remote input"),
            if (hostStatus.inputReady) strings.text("已就绪", "Ready") else strings.text("需授权", "Required"),
            if (android) {
                strings.text("在无障碍设置中打开 AnkiDesk 服务，再返回此页检查状态。", "Turn on the AnkiDesk accessibility service and return here.")
            } else {
                strings.text("在隐私与安全性 → 辅助功能中允许当前的 AnkiDesk。", "Enable this copy of AnkiDesk under Privacy & Security → Accessibility.")
            },
            hostStatus.inputReady,
            if (mac) strings.text("打开辅助功能", "Open Accessibility") else strings.hostOpenAccessibilityButton,
            onOpenAccessibilitySettings,
        )
        AnkiButton(
            strings.text("重新检查", "Check readiness again"),
            { onIntent(DevicesIntent.RefreshHostReadiness) },
            variant = AnkiButtonVariant.Secondary,
            icon = AnkiIconType.Refresh,
        )
        HostPasswordCard(hostStatus, strings, onIntent, saveState)
    }
}

@Suppress("DEPRECATION")
@Composable
private fun ConnectCodeHostCard(
    device: Device?,
    busy: Boolean,
    strings: DevicesStrings,
    onIntent: (DevicesIntent) -> Unit,
) {
    val clipboard = LocalClipboardManager.current
    val formatted = device?.connectCode?.takeIf(String::isNotBlank)?.let(::formatConnectCode) ?: "— — —"
    val allowCode = device?.allowCodeConnect ?: true
    AnkiCard(Modifier.fillMaxWidth()) {
        Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
            AnkiText(strings.text("本机连接码", "This device's connect code"), style = AnkiTheme.typography.label)
            Row(Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                SelectionContainer(Modifier.weight(1f)) {
                    AnkiText(formatted, style = AnkiTheme.typography.title)
                }
                AnkiIconButton(
                    icon = AnkiIconType.Copy,
                    contentDescription = strings.text("复制", "Copy"),
                    onClick = { device?.connectCode?.takeIf(String::isNotBlank)?.let { clipboard.setText(AnnotatedString(it)) } },
                    enabled = !device?.connectCode.isNullOrBlank(),
                )
                AnkiIconButton(
                    icon = AnkiIconType.Refresh,
                    contentDescription = strings.text("换一个", "Rotate"),
                    onClick = { onIntent(DevicesIntent.RotateConnectCode) },
                    enabled = !busy && device != null,
                )
            }
            AccessSwitchRow(
                strings.text("允许被控码连接", "Allow connect code access"),
                allowCode,
            ) { enabled ->
                if (!busy && device != null) onIntent(DevicesIntent.SetAllowCodeConnect(enabled))
            }
        }
    }
}

@Composable
private fun HostAccessSummary(hostStatus: HostAgentStatus, strings: DevicesStrings, onIntent: (DevicesIntent) -> Unit, ready: Boolean) {
    AnkiCard(Modifier.fillMaxWidth()) {
        Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
            val status =
                when {
                    hostStatus.activeSessionId != null -> strings.hostActiveGuestBanner
                    !hostStatus.hostingEnabled -> strings.text("远程访问已关闭", "Remote access is off")
                    ready -> strings.text("已就绪，可以连接", "Ready for connections")
                    else -> strings.text("完成以下设置以开始被控", "Finish setup to accept connections")
                }
            AnkiText(
                status,
                style = AnkiTheme.typography.title,
                color = if (hostStatus.hostingEnabled && ready) AnkiTheme.colors.primary else AnkiTheme.colors.textPrimary,
            )
            AnkiButton(
                if (hostStatus.hostingEnabled) {
                    strings.text("停止远程访问", "Stop remote access")
                } else {
                    strings.text("开启远程访问", "Enable remote access")
                },
                { onIntent(DevicesIntent.SetHostingEnabled(!hostStatus.hostingEnabled)) },
                variant = if (hostStatus.hostingEnabled) AnkiButtonVariant.Danger else AnkiButtonVariant.Primary,
            )
            if (hostStatus.activeSessionId != null) {
                AnkiButton(
                    strings.hostDisconnectGuestButton,
                    { onIntent(DevicesIntent.DisconnectGuest) },
                    variant = AnkiButtonVariant.Danger,
                )
            }
            if (hostStatus.activeSessionId != null) {
                val route = if (hostStatus.usingRelay) strings.text("中继 · 仅同步文字", "Relay · Text clipboard only") else strings.text("直连", "Direct")
                AnkiText(route, color = AnkiTheme.colors.textSecondary)
            } else if (hostStatus.relayStatus == RelayStatus.Denied) {
                AnkiText(strings.text("中继暂不可用，请尝试直连。", "Relay unavailable. Try connecting directly."))
            } else if (hostStatus.relayStatus == RelayStatus.Stopped) {
                AnkiText(strings.text("中继授权已结束。", "Relay authorization ended."))
            } else if (hostStatus.statusDetail.isNotBlank()) {
                AnkiText(strings.text("操作失败，请重新检查设备状态。", "Check device readiness and try again."), color = AnkiTheme.colors.danger)
            }
        }
    }
}

@Composable
private fun HostPasswordCard(
    hostStatus: HostAgentStatus,
    strings: DevicesStrings,
    onIntent: (DevicesIntent) -> Unit,
    saveState: HostAccessSaveState,
) {
    val passwordState = remember { TextFieldState() }
    val saving = saveState == HostAccessSaveState.Saving
    val draft = passwordState.text.toString()
    val tooShort = draft.isNotEmpty() && draft.length < MIN_HOST_PASSWORD_LENGTH
    AnkiCard(Modifier.fillMaxWidth()) {
        Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
            AnkiText(strings.text("统一访问密码", "Unified access password"), style = AnkiTheme.typography.label)
            val requireLabel = strings.text("要求输入本机访问密码", "Require this device’s access password")
            AccessSwitchRow(requireLabel, hostStatus.requireAccessPassword, enabled = !saving) {
                onIntent(DevicesIntent.SetRequireAccessPassword(it))
            }
            if (saving) {
                AnkiText(strings.text("正在保存…", "Saving…"), color = AnkiTheme.colors.textSecondary)
            } else if (saveState == HostAccessSaveState.Failed) {
                AnkiText(
                    strings.text("无法读取或保存本机访问设置，请重试。", "Could not load or save access settings. Please try again."),
                    color = AnkiTheme.colors.danger,
                )
            }
            AnkiText(
                strings.text(
                    "默认关闭。开启后，同账号与连接码接入均需验证此密码（至少 6 位）。",
                    "Off by default. When on, both same-account and connect-code access require this password (min 6 characters).",
                ),
                color = AnkiTheme.colors.textSecondary,
            )
            AnkiTextField(
                passwordState,
                Modifier.fillMaxWidth(),
                placeholder =
                    if (hostStatus.hasAccessPassword) {
                        strings.text("访问密码已保存", "Access password saved")
                    } else {
                        strings.hostPasswordPlaceholder
                    },
                isPassword = true,
            )
            if (tooShort) {
                AnkiText(
                    strings.text("访问密码至少需要 6 位字符。", "Access password must be at least 6 characters."),
                    color = AnkiTheme.colors.danger,
                )
            }
            AnkiButton(strings.hostSavePasswordButton, {
                val password = passwordState.text.toString()
                if (password.length >= MIN_HOST_PASSWORD_LENGTH) {
                    passwordState.edit { replace(0, length, "") }
                    onIntent(DevicesIntent.SaveHostPassword(password))
                }
            }, enabled = !saving && draft.length >= MIN_HOST_PASSWORD_LENGTH, variant = AnkiButtonVariant.Secondary)
            if (hostStatus.hasAccessPassword) {
                AnkiButton(strings.text("清除访问密码", "Clear access password"), {
                    passwordState.edit { replace(0, length, "") }
                    onIntent(DevicesIntent.SaveHostPassword(""))
                }, enabled = !saving, variant = AnkiButtonVariant.Secondary)
            }
        }
    }
}

@Composable
private fun HostPermissionCard(title: String, status: String, hint: String, ready: Boolean, action: String, onAction: (() -> Unit)?) {
    AnkiCard(Modifier.fillMaxWidth()) {
        Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
            val tint = if (ready) AnkiTheme.colors.success else AnkiTheme.colors.warning
            Row(
                Modifier.fillMaxWidth(),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                AnkiIcon(if (ready) AnkiIconType.Shield else AnkiIconType.Display, tint = tint, size = 18.dp)
                AnkiText(title, Modifier.weight(1f), style = AnkiTheme.typography.label)
                AnkiText(
                    status,
                    Modifier.background(tint.copy(alpha = 0.12f), CircleShape).padding(horizontal = 12.dp, vertical = 5.dp),
                    color = tint,
                )
            }
            if (!ready && onAction != null) {
                AnkiText(hint, color = AnkiTheme.colors.textSecondary)
                AnkiButton(action, onAction, variant = AnkiButtonVariant.Secondary)
            }
        }
    }
}

@Composable
internal fun RemoteConnectSection(
    device: Device,
    forceRelay: Boolean,
    strings: DevicesStrings,
    hosting: Boolean,
    canRemember: Boolean,
    hasSavedPassword: Boolean,
    onForceRelayChange: (Boolean) -> Unit,
    onForgetPassword: () -> Unit,
    onConnect: (String, Boolean, ConnectionPasswordKind, Int) -> Unit,
) {
    val passwordState = remember { TextFieldState() }
    var rememberPassword by remember(hasSavedPassword) { mutableStateOf(hasSavedPassword) }
    val canConnect = device.online && !hosting
    Column(verticalArrangement = Arrangement.spacedBy(AnkiTheme.dimens.space)) {
        AnkiText(strings.connectSectionTitle, style = AnkiTheme.typography.label)
        AnkiTextField(
            state = passwordState,
            modifier = Modifier.fillMaxWidth(),
            placeholder =
                if (hasSavedPassword) {
                    strings.text("已保存连接密码", "Connection password saved")
                } else {
                    strings.connectPasswordPlaceholder
                },
            isPassword = true,
            enabled = canConnect,
        )
        PermanentConnectionOptions(strings, canConnect, canRemember, hasSavedPassword, rememberPassword, onForgetPassword) {
            rememberPassword = it
        }
        AccessSwitchRow(strings.connectForceRelayLabel, forceRelay, onChange = onForceRelayChange)
        if (hosting) {
            AnkiText(
                strings.text("请先在「远控」停止接收远程控制。", "Stop remote access on the Remote tab before connecting."),
                color = AnkiTheme.colors.textSecondary,
            )
        } else if (!device.online) {
            AnkiText(strings.connectOfflineHint, color = AnkiTheme.colors.textSecondary)
        }
        AnkiButton(
            text = strings.connectButton,
            onClick = {
                val password = passwordState.text.toString()
                passwordState.edit { replace(0, length, "") }
                onConnect(password, rememberPassword, ConnectionPasswordKind.Permanent, 1)
            },
            modifier = Modifier.fillMaxWidth(),
            enabled = canConnect,
            variant = AnkiButtonVariant.Primary,
            icon = AnkiIconType.Connect,
        )
    }
}

@Composable
private fun PermanentConnectionOptions(
    strings: DevicesStrings,
    canConnect: Boolean,
    canRemember: Boolean,
    hasSavedPassword: Boolean,
    remember: Boolean,
    onForget: () -> Unit,
    onRemember: (Boolean) -> Unit,
) {
    if (canRemember) AccessSwitchRow(strings.text("记住连接密码", "Remember connection password"), remember, onChange = onRemember)
    if (hasSavedPassword) {
        AnkiButton(strings.text("忘记已保存密码", "Forget saved password"), onForget, variant = AnkiButtonVariant.Secondary)
    } else if (canConnect) {
        AnkiText(
            strings.text("可先留空；如果远端要求密码，将提示输入。", "Leave blank to try connecting without a password."),
            color = AnkiTheme.colors.textSecondary,
        )
    }
}

@Composable
private fun AccessSwitchRow(label: String, checked: Boolean, enabled: Boolean = true, onChange: (Boolean) -> Unit) {
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween, verticalAlignment = Alignment.CenterVertically) {
        AnkiText(label, Modifier.weight(1f), color = AnkiTheme.colors.textSecondary)
        AnkiSwitch(checked, onChange, accessibilityLabel = label, enabled = enabled)
    }
}
