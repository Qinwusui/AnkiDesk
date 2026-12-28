package io.github.ankidesk.feature.devices

import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import io.github.ankidesk.domain.session.VideoQualityPreset
import io.github.ankidesk.ui.designsystem.AnkiButton
import io.github.ankidesk.ui.designsystem.AnkiButtonVariant
import io.github.ankidesk.ui.designsystem.AnkiCard
import io.github.ankidesk.ui.designsystem.AnkiIconType
import io.github.ankidesk.ui.designsystem.AnkiParticleBackground
import io.github.ankidesk.ui.designsystem.AnkiText
import io.github.ankidesk.ui.designsystem.AnkiTheme

@Composable
fun DevicesScreen(
    store: DevicesStore,
    isZh: Boolean,
    onToggleLanguage: () -> Unit,
    darkTheme: Boolean,
    onToggleTheme: () -> Unit,
    onRequestScreenCapture: (() -> Unit)? = null,
    onOpenAccessibilitySettings: (() -> Unit)? = null,
    modifier: Modifier = Modifier,
    platformSettings: (@Composable () -> Unit)? = null,
    transferCount: Int? = null,
    onTransfer: (String?) -> Unit = {},
    qualityPreset: VideoQualityPreset = VideoQualityPreset.Smart,
    onQualityPresetChanged: ((VideoQualityPreset) -> Unit)? = null,
    autoClipboard: Boolean? = null,
    onAutoClipboardChanged: ((Boolean) -> Unit)? = null,
    orientationLock: String? = null,
    onOrientationLockChanged: ((String) -> Unit)? = null,
    displayScaleMode: String? = null,
    onDisplayScaleModeChanged: ((String) -> Unit)? = null,
    hostAccessSaveState: HostAccessSaveState = HostAccessSaveState.Idle,
    proxySummary: String? = null,
    proxyDegraded: Boolean = false,
    onOpenProxySettings: (() -> Unit)? = null,
    onRetryProxy: (() -> Unit)? = null,
) {
    val state by store.state.collectAsState()
    val strings = devicesStrings(isZh)
    var page by remember(store) { mutableStateOf(DevicesPage.Remote) }
    var requestedDeviceId by remember(store) { mutableStateOf<String?>(null) }
    LaunchedEffect(store) { store.dispatch(DevicesIntent.Start) }
    LaunchedEffect(store, state.selectedDeviceId) {
        state.selectedDeviceId?.let { store.dispatch(DevicesIntent.SavedPassword(it)) }
    }
    AnkiParticleBackground(modifier = modifier) {
        BoxWithConstraints(
            Modifier
                .fillMaxSize()
                .windowInsetsPadding(WindowInsets.safeDrawing)
                .imePadding()
                .padding(16.dp),
        ) {
            val navLayout =
                when {
                    maxWidth >= 840.dp && maxHeight >= 480.dp -> DevicesNavLayout.Sidebar
                    maxWidth >= 600.dp && maxHeight >= 480.dp -> DevicesNavLayout.Rail
                    else -> DevicesNavLayout.BottomBar
                }
            val focusDetails = maxHeight < 260.dp && page == DevicesPage.Devices && requestedDeviceId != null
            val compactEditing = maxHeight < 260.dp
            val onNavigate: (DevicesPage) -> Unit = {
                page = it
                requestedDeviceId = null
            }
            val showTransfers = page == DevicesPage.Devices && transferCount != null && maxHeight >= 320.dp
            Row(Modifier.fillMaxSize(), horizontalArrangement = Arrangement.spacedBy(if (navLayout == DevicesNavLayout.BottomBar) 0.dp else 16.dp)) {
                if (navLayout == DevicesNavLayout.Sidebar) {
                    DevicesNavigation(page, onNavigate, strings, state, DevicesNavLayout.Sidebar, Modifier.width(188.dp).fillMaxHeight())
                } else if (navLayout == DevicesNavLayout.Rail) {
                    DevicesNavigation(page, onNavigate, strings, state, DevicesNavLayout.Rail, Modifier.width(92.dp).fillMaxHeight())
                }
                Column(Modifier.weight(1f).fillMaxHeight(), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                    if (showTransfers) {
                        val count = if (transferCount == 0) "" else " · $transferCount"
                        val label = strings.text("文件传输", "File transfer") + count
                        AnkiButton(
                            label,
                            { onTransfer(requestedDeviceId ?: state.selectedDeviceId) },
                            Modifier.fillMaxWidth(),
                            variant = AnkiButtonVariant.Secondary,
                            icon = AnkiIconType.Transfer,
                        )
                    }
                    Box(Modifier.weight(1f).fillMaxWidth()) {
                        DevicesPageContent(
                            page = page,
                            state = state,
                            strings = strings,
                            onIntent = store::dispatch,
                            requestedDeviceId = requestedDeviceId,
                            onDetailsRequest = { requestedDeviceId = it },
                            isZh = isZh,
                            onToggleLanguage = onToggleLanguage,
                            darkTheme = darkTheme,
                            onToggleTheme = onToggleTheme,
                            onRequestScreenCapture = onRequestScreenCapture,
                            onOpenAccessibilitySettings = onOpenAccessibilitySettings,
                            hostAccessSaveState = hostAccessSaveState,
                            platformSettings = platformSettings,
                            navigation =
                                if (compactEditing && !focusDetails) {
                                    { DevicesNavigation(page, onNavigate, strings, state, DevicesNavLayout.BottomBar) }
                                } else {
                                    null
                                },
                            qualityPreset = qualityPreset,
                            onQualityPresetChanged = onQualityPresetChanged,
                            autoClipboard = autoClipboard,
                            onAutoClipboardChanged = onAutoClipboardChanged,
                            orientationLock = orientationLock,
                            onOrientationLockChanged = onOrientationLockChanged,
                            displayScaleMode = displayScaleMode,
                            onDisplayScaleModeChanged = onDisplayScaleModeChanged,
                            proxySummary = proxySummary,
                            proxyDegraded = proxyDegraded,
                            onOpenProxySettings = onOpenProxySettings,
                            onRetryProxy = onRetryProxy,
                        )
                    }
                    if (navLayout == DevicesNavLayout.BottomBar && !focusDetails && !compactEditing) {
                        DevicesNavigation(page, onNavigate, strings, state, DevicesNavLayout.BottomBar)
                    }
                }
            }
        }
    }
}

@Composable
internal fun PageHeading(title: String, subtitle: String) {
    Column(verticalArrangement = Arrangement.spacedBy(4.dp)) {
        AnkiText(title, style = AnkiTheme.typography.title)
        AnkiText(subtitle, color = AnkiTheme.colors.textSecondary)
    }
}

@Composable
internal fun DeviceDiscovery(
    state: DevicesUiState,
    strings: DevicesStrings,
    onIntent: (DevicesIntent) -> Unit,
    requestedDeviceId: String?,
    onDetailsRequest: (String?) -> Unit,
    modifier: Modifier,
) {
    BoxWithConstraints(modifier) {
        val split = maxWidth >= 640.dp && maxHeight >= 400.dp
        val compact = maxWidth >= 600.dp && maxHeight < 400.dp
        if (!split && requestedDeviceId != null) {
            val detailScroll = rememberScrollState()
            Column(
                Modifier.fillMaxSize().verticalScroll(detailScroll),
                verticalArrangement = Arrangement.spacedBy(12.dp),
            ) {
                AnkiButton(
                    strings.text("返回列表", "Back to devices"),
                    { onDetailsRequest(null) },
                    variant = AnkiButtonVariant.Secondary,
                    icon = AnkiIconType.Back,
                )
                if (state.devices.any { it.id == requestedDeviceId }) {
                    DeviceDetailPane(
                        state.copy(selectedDeviceId = requestedDeviceId),
                        strings,
                        onIntent,
                        null,
                        Modifier.fillMaxWidth(),
                        scrollBody = false,
                    )
                } else {
                    AnkiCard { AnkiText(strings.text("这台设备已不可用，请返回设备列表。", "This device is no longer available. Return to your devices.")) }
                }
            }
        } else {
            Column(Modifier.fillMaxSize(), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                val summary =
                    strings.text(
                        "${state.devices.count { it.online }} 台在线 · 共 ${state.devices.size} 台设备",
                        "${state.devices.count { it.online }} online · ${state.devices.size} devices",
                    )
                if (compact) {
                    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.SpaceBetween) {
                        PageHeading(strings.title, summary)
                        DeviceListTools(state, strings, onIntent)
                    }
                } else {
                    PageHeading(strings.title, summary)
                    DeviceListTools(state, strings, onIntent)
                }
                Row(Modifier.weight(1f).fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(16.dp)) {
                    DeviceCollectionPane(
                        state,
                        strings,
                        {
                            onIntent(DevicesIntent.SelectDevice(it))
                            onDetailsRequest(it)
                        },
                        onIntent,
                        Modifier.weight(1f).fillMaxHeight(),
                        onQuickConnect = { device ->
                            onIntent(DevicesIntent.ConnectDevice(device.id, device.name, "", displays = 1))
                        },
                    )
                    if (split) DeviceDetailPane(state, strings, onIntent, null, Modifier.width(300.dp).fillMaxHeight(), showError = false)
                }
            }
        }
    }
}

@Composable
private fun DevicesPageContent(
    page: DevicesPage,
    state: DevicesUiState,
    strings: DevicesStrings,
    onIntent: (DevicesIntent) -> Unit,
    requestedDeviceId: String?,
    onDetailsRequest: (String?) -> Unit,
    isZh: Boolean,
    onToggleLanguage: () -> Unit,
    darkTheme: Boolean,
    onToggleTheme: () -> Unit,
    onRequestScreenCapture: (() -> Unit)?,
    onOpenAccessibilitySettings: (() -> Unit)?,
    hostAccessSaveState: HostAccessSaveState,
    platformSettings: (@Composable () -> Unit)?,
    navigation: (@Composable () -> Unit)?,
    qualityPreset: VideoQualityPreset,
    onQualityPresetChanged: ((VideoQualityPreset) -> Unit)?,
    autoClipboard: Boolean?,
    onAutoClipboardChanged: ((Boolean) -> Unit)?,
    orientationLock: String?,
    onOrientationLockChanged: ((String) -> Unit)?,
    displayScaleMode: String?,
    onDisplayScaleModeChanged: ((String) -> Unit)?,
    proxySummary: String?,
    proxyDegraded: Boolean,
    onOpenProxySettings: (() -> Unit)?,
    onRetryProxy: (() -> Unit)?,
) {
    when (page) {
        DevicesPage.Remote -> {
            Column(
                Modifier.fillMaxSize().verticalScroll(rememberScrollState()),
                verticalArrangement = Arrangement.spacedBy(16.dp),
            ) {
                navigation?.invoke()
                PageError(state.issue, strings)
                PageHeading(strings.text("远程控制", "Remote Control"), strings.text("输入连接码或直接连接在线设备", "Connect by code or tap an online device"))
                ConnectByCodeCard(
                    hosting = state.hostStatus.hostingEnabled || state.hostStatus.activeSessionId != null,
                    strings = strings,
                    onConnect = { code, pass -> onIntent(DevicesIntent.ConnectByCode(code, pass)) },
                )
                val quickDevices = state.devices.filter { it.online && it.id != state.currentDeviceId && it.platform.canBeControlled }
                if (quickDevices.isNotEmpty()) {
                    Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                        AnkiText(strings.text("快速连接", "Quick connect"), style = AnkiTheme.typography.label, color = AnkiTheme.colors.textSecondary)
                        Row(Modifier.horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                            quickDevices.forEach { device ->
                                key(device.id) { QuickConnectDevice(device, state, strings, onIntent) }
                            }
                        }
                    }
                }
                if (state.canHostLocally) {
                    key(state.user.id) {
                        LocalHostControlCard(
                            hostStatus = state.hostStatus,
                            strings = strings,
                            onIntent = onIntent,
                            onRequestScreenCapture = onRequestScreenCapture,
                            onOpenAccessibilitySettings = onOpenAccessibilitySettings,
                            localPlatform = state.currentDevice?.platform,
                            currentDevice = state.currentDevice,
                            connectCodeBusy = state.connectCodeBusy,
                            saveState = hostAccessSaveState,
                        )
                    }
                } else {
                    AnkiCard { AnkiText(strings.controllerOnlyNotice) }
                }
            }
        }

        DevicesPage.Devices -> {
            DeviceDiscovery(
                state,
                strings,
                onIntent,
                requestedDeviceId,
                onDetailsRequest,
                Modifier.fillMaxSize(),
            )
        }

        DevicesPage.Settings -> {
            DevicesPreferences(
                state = state,
                strings = strings,
                isZh = isZh,
                onToggleLanguage = onToggleLanguage,
                darkTheme = darkTheme,
                onToggleTheme = onToggleTheme,
                onSignOut = { onIntent(DevicesIntent.SignOut) },
                onSensitivityChanged = { onIntent(DevicesIntent.SetTrackpadSensitivity(it)) },
                platformSettings = platformSettings,
                navigation = navigation,
                qualityPreset = qualityPreset,
                onQualityPresetChanged = onQualityPresetChanged,
                autoClipboard = autoClipboard,
                onAutoClipboardChanged = onAutoClipboardChanged,
                orientationLock = orientationLock,
                onOrientationLockChanged = onOrientationLockChanged,
                displayScaleMode = displayScaleMode,
                onDisplayScaleModeChanged = onDisplayScaleModeChanged,
                proxySummary = proxySummary,
                proxyDegraded = proxyDegraded,
                onOpenProxySettings = onOpenProxySettings,
                onRetryProxy = onRetryProxy,
            )
        }
    }
}

@Composable
internal fun PageError(issue: DeviceIssue?, strings: DevicesStrings) {
    val message =
        when (issue) {
            DeviceIssue.Refresh -> strings.text("无法刷新设备列表，请检查网络后重试。", "Unable to refresh devices. Check your network and retry.")
            DeviceIssue.UpdateCode -> strings.text("无法更新连接码，请稍后重试。", "Could not update the connect code. Try again later.")
            DeviceIssue.InvalidCode -> strings.text("请输入 9 位有效连接码（首位 1–9）", "Enter a 9-digit code starting with 1–9.")
            DeviceIssue.Revoke -> strings.text("无法移除设备，请稍后重试。", "Could not remove this device. Try again later.")
            DeviceIssue.SaveRemark -> strings.text("无法保存设备备注，请重试。", "Could not save this device nickname. Please try again.")
            null -> return
        }
    AnkiText(message, color = AnkiTheme.colors.danger)
}
