package io.github.ankidesk.ui.app

import androidx.compose.foundation.background
import androidx.compose.foundation.isSystemInDarkTheme
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.SideEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.compositionLocalOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.key
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.input.key.onPreviewKeyEvent
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.launch
import io.github.ankidesk.domain.auth.SessionState
import io.github.ankidesk.domain.session.ConnectionPasswordKind
import io.github.ankidesk.domain.session.ProxyMode
import io.github.ankidesk.domain.session.RemoteMouseButton
import io.github.ankidesk.domain.session.RemoteSessionPhase
import io.github.ankidesk.domain.session.RemoteSessionState
import io.github.ankidesk.domain.session.VideoQualityPreset
import io.github.ankidesk.feature.auth.AuthScreen
import io.github.ankidesk.feature.auth.AuthStore
import io.github.ankidesk.feature.devices.DeviceConnectionTarget
import io.github.ankidesk.feature.devices.DeviceConnections
import io.github.ankidesk.feature.devices.DevicesScreen
import io.github.ankidesk.feature.devices.DevicesStore
import io.github.ankidesk.feature.session.DisplayScaleMode
import io.github.ankidesk.feature.session.SessionInputMode
import io.github.ankidesk.feature.session.SessionIntent
import io.github.ankidesk.feature.session.SessionScreen
import io.github.ankidesk.feature.session.SessionStore
import io.github.ankidesk.session.SessionExchange
import io.github.ankidesk.ui.designsystem.AnkiAppRoot
import io.github.ankidesk.ui.designsystem.AnkiButton
import io.github.ankidesk.ui.designsystem.AnkiButtonVariant
import io.github.ankidesk.ui.designsystem.AnkiCard
import io.github.ankidesk.ui.designsystem.AnkiText
import io.github.ankidesk.ui.designsystem.AnkiTheme

/** Platform settings use the same reactive language as the shared shell. */
val LocalAppChinese = compositionLocalOf { false }

/** Root of the shared mobile UI. */
@Composable
fun App(
    graph: AnkiAppGraph = rememberDefaultAnkiAppGraph(),
    platformSettings: (@Composable () -> Unit)? = null,
    onLanguageChanged: ((Boolean) -> Unit)? = null,
    nativePinches: Flow<Float>? = null,
    renderRemoteSession: Boolean = true,
) {
    val systemDark = isSystemInDarkTheme()
    var darkOverride by remember(graph) { mutableStateOf(graph.clientPreferences.theme?.let { it == "dark" }) }
    var isZh by remember(graph) { mutableStateOf(graph.clientPreferences.language?.let { it == "zh" } ?: isSystemChinese()) }
    var qualityPreset by remember(graph) { mutableStateOf(VideoQualityPreset.fromKey(graph.clientPreferences.qualityPreset)) }
    var autoClipboard by remember(graph) { mutableStateOf(graph.clientPreferences.autoClipboard) }
    var orientationLock by remember(graph) { mutableStateOf(graph.clientPreferences.orientationLock) }
    var displayScaleMode by remember(graph) { mutableStateOf(graph.clientPreferences.displayScaleMode) }
    val darkTheme = darkOverride ?: systemDark
    SideEffect { onLanguageChanged?.invoke(isZh) }
    val toggleLanguage = { isZh = persistLanguage(graph.clientPreferences, !isZh) }
    val toggleTheme = {
        darkOverride = !darkTheme
        graph.clientPreferences.theme = if (!darkTheme) "dark" else "light"
    }
    val session by graph.observeSession().collectAsState(initial = SessionState.Loading)
    val remoteSession by graph.observeRemoteSession().collectAsState()
    val videoSink by graph.remoteVideoSink.collectAsState()
    val fileCenter by graph.transfers.collectAsState()
    val filePanel = rememberFilePanel(fileCenter.takeIf { session is SessionState.SignedIn })
    val controllerExchange by graph.controllerExchange.collectAsState()
    val hostExchange by graph.hostExchange.collectAsState()
    val proxyState by graph.proxyState.collectAsState()
    var proxyDialogOpen by remember(graph) { mutableStateOf(false) }
    val proxySummary =
        when {
            proxyState.degraded ->
                if (isZh) "代理不可用，已临时降级直连" else "Proxy unavailable (using direct fallback)"
            proxyState.saved.mode == ProxyMode.Direct ->
                if (isZh) "直连" else "Direct"
            proxyState.saved.mode == ProxyMode.System ->
                if (isZh) "跟随系统代理" else "System proxy"
            else -> "${proxyState.saved.mode.name.uppercase()} ${proxyState.saved.host}:${proxyState.saved.port}"
        }
    val scope = rememberCoroutineScope()
    val deviceConnections = rememberDeviceConnections(graph, session as? SessionState.SignedIn)

    PlatformSystemAppearance(darkTheme, renderRemoteSession && remoteSession.phase != RemoteSessionPhase.Idle)
    CompositionLocalProvider(LocalAppChinese provides isZh) {
        AnkiAppRoot(darkTheme = darkTheme) {
            Box(Modifier.fillMaxSize()) {
                when {
                    renderRemoteSession && remoteSession.phase != RemoteSessionPhase.Idle -> {
                        SessionDestination(
                            graph = graph,
                            videoSink = videoSink,
                            isZh = isZh,
                            scope = scope,
                            remote = remoteSession,
                            deviceConnections = deviceConnections,
                            nativePinches = nativePinches,
                            exchange = controllerExchange,
                            files = filePanel,
                            useFloatingBall = false,
                            autoClipboard = autoClipboard,
                            onToggleAutoClipboard = {
                                autoClipboard = it
                                graph.clientPreferences.autoClipboard = it
                            },
                            onQualityPresetSelected = {
                                qualityPreset = it
                                graph.clientPreferences.qualityPreset = it.name.lowercase()
                            },
                        )
                    }

                    session is SessionState.Loading -> {
                        LoadingDestination()
                    }

                    session is SessionState.SignedOut -> {
                        AuthDestination(
                            graph = graph,
                            pendingEmail = null,
                            isZh = isZh,
                            onToggleLanguage = toggleLanguage,
                            darkTheme = darkTheme,
                            onToggleTheme = toggleTheme,
                            scope = scope,
                            proxyActive = proxyState.saved.mode != ProxyMode.Direct,
                            proxyDegraded = proxyState.degraded,
                            onOpenProxySettings = { proxyDialogOpen = true },
                        )
                    }

                    session is SessionState.VerificationPending -> {
                        val pending = session as SessionState.VerificationPending
                        AuthDestination(
                            graph = graph,
                            pendingEmail = pending.email,
                            isZh = isZh,
                            onToggleLanguage = toggleLanguage,
                            darkTheme = darkTheme,
                            onToggleTheme = toggleTheme,
                            scope = scope,
                            proxyActive = proxyState.saved.mode != ProxyMode.Direct,
                            proxyDegraded = proxyState.degraded,
                            onOpenProxySettings = { proxyDialogOpen = true },
                        )
                    }

                    session is SessionState.SignedIn -> {
                        DevicesDestination(
                            graph = graph,
                            state = session as SessionState.SignedIn,
                            filePanel = filePanel,
                            deviceConnections = deviceConnections,
                            platformSettings = platformSettings,
                            isZh = isZh,
                            onToggleLanguage = toggleLanguage,
                            darkTheme = darkTheme,
                            onToggleTheme = toggleTheme,
                            qualityPreset = qualityPreset,
                            onQualityPresetChanged = {
                                qualityPreset = it
                                graph.clientPreferences.qualityPreset = it.name.lowercase()
                            },
                            autoClipboard = autoClipboard,
                            onAutoClipboardChanged = {
                                autoClipboard = it
                                graph.clientPreferences.autoClipboard = it
                            },
                            orientationLock = orientationLock,
                            onOrientationLockChanged = {
                                orientationLock = it
                                graph.clientPreferences.orientationLock = it
                            },
                            displayScaleMode = displayScaleMode,
                            onDisplayScaleModeChanged = {
                                displayScaleMode = it
                                graph.clientPreferences.displayScaleMode = it
                            },
                            proxySummary = proxySummary,
                            proxyDegraded = proxyState.degraded,
                            onOpenProxySettings = { proxyDialogOpen = true },
                            onRetryProxy = { scope.launch { graph.retryProxy() } },
                            scope = scope,
                        )
                    }
                }
                if (proxyState.degraded && !proxyDialogOpen && !(renderRemoteSession && remoteSession.phase != RemoteSessionPhase.Idle)) {
                    AnkiCard(
                        modifier =
                            Modifier
                                .align(Alignment.TopCenter)
                                .statusBarsPadding()
                                .padding(horizontal = 16.dp, vertical = 8.dp)
                                .fillMaxWidth(),
                    ) {
                        Row(
                            Modifier.fillMaxWidth(),
                            horizontalArrangement = Arrangement.spacedBy(8.dp),
                            verticalAlignment = Alignment.CenterVertically,
                        ) {
                            AnkiText(
                                if (isZh) "代理不可用，已临时降级直连" else "Proxy unavailable · direct fallback",
                                modifier = Modifier.weight(1f),
                                color = AnkiTheme.colors.danger,
                            )
                            AnkiButton(
                                if (isZh) "重试" else "Retry",
                                { scope.launch { graph.retryProxy() } },
                                variant = AnkiButtonVariant.Secondary,
                            )
                            AnkiButton(
                                if (isZh) "设置" else "Settings",
                                { proxyDialogOpen = true },
                                variant = AnkiButtonVariant.Secondary,
                            )
                        }
                    }
                }
                if (proxyDialogOpen) {
                    ProxySettingsDialog(
                        graph = graph,
                        isZh = isZh,
                        onDismiss = { proxyDialogOpen = false },
                    )
                }
                if (filePanel != null) {
                    key(filePanel) {
                        FileTransferPanel(graph, filePanel, (session as? SessionState.SignedIn)?.currentDeviceId, isZh)
                    }
                }
                val exchange = hostExchange.takeIf { remoteSession.phase == RemoteSessionPhase.Idle }
                if (session is SessionState.SignedIn && exchange != null) {
                    key(exchange) {
                        if (clipboardSupported) {
                            AutoClipboardEffect(exchange, autoClipboard)
                        }
                        ExchangePanel(exchange, isZh, Modifier.align(Alignment.BottomCenter).padding(12.dp))
                    }
                }
            }
        }
    }
}

/** Platform pointer-capture events forwarded into the active remote session without exposing feature types. */
interface CapturedPointerSink {
    fun move(deltaNormX: Float, deltaNormY: Float)

    fun button(button: RemoteMouseButton, down: Boolean)

    fun scroll(deltaX: Float, deltaY: Float)
}

/** Dedicated full-screen remote session host used by Android's immersive `SessionActivity`. */
@Composable
fun SessionHostApp(
    graph: AnkiAppGraph,
    foregroundTick: Int = 0,
    orientationLock: String = "auto_landscape",
    onOrientationLockChanged: ((String) -> Unit)? = null,
    pointerCaptureEnabled: Boolean = false,
    onTogglePointerCapture: ((Boolean) -> Unit)? = null,
    bindCapturedPointerSink: ((CapturedPointerSink?) -> Unit) = {},
    backMenuToggleTick: Int = 0,
    clipboardForeground: Boolean = true,
) {
    val systemDark = isSystemInDarkTheme()
    val darkTheme = remember(graph, foregroundTick) { graph.clientPreferences.theme?.let { it == "dark" } } ?: systemDark
    val isZh = remember(graph, foregroundTick) { graph.clientPreferences.language?.let { it == "zh" } ?: isSystemChinese() }
    var autoClipboard by remember(graph) { mutableStateOf(graph.clientPreferences.autoClipboard) }
    val session by graph.observeSession().collectAsState(initial = SessionState.Loading)
    val remoteSession by graph.observeRemoteSession().collectAsState()
    val videoSink by graph.remoteVideoSink.collectAsState()
    val fileCenter by graph.transfers.collectAsState()
    val filePanel = rememberFilePanel(fileCenter.takeIf { session is SessionState.SignedIn })
    val controllerExchange by graph.controllerExchange.collectAsState()
    val scope = rememberCoroutineScope()
    val deviceConnections = rememberDeviceConnections(graph, session as? SessionState.SignedIn)

    PlatformSystemAppearance(darkTheme, remoteSession = true)
    CompositionLocalProvider(LocalAppChinese provides isZh) {
        AnkiAppRoot(darkTheme = darkTheme) {
            Box(Modifier.fillMaxSize()) {
                SessionDestination(
                    graph = graph,
                    videoSink = videoSink,
                    isZh = isZh,
                    scope = scope,
                    remote = remoteSession,
                    deviceConnections = deviceConnections,
                    nativePinches = null,
                    exchange = controllerExchange,
                    files = filePanel,
                    useFloatingBall = true,
                    foregroundTick = foregroundTick,
                    autoClipboard = autoClipboard && clipboardForeground,
                    onToggleAutoClipboard = {
                        autoClipboard = it
                        graph.clientPreferences.autoClipboard = it
                    },
                    onQualityPresetSelected = {
                        graph.clientPreferences.qualityPreset = it.name.lowercase()
                    },
                    orientationLock = orientationLock,
                    onOrientationLockChanged = onOrientationLockChanged,
                    pointerCaptureEnabled = pointerCaptureEnabled,
                    onTogglePointerCapture = onTogglePointerCapture,
                    bindCapturedPointerSink = bindCapturedPointerSink,
                    backMenuToggleTick = backMenuToggleTick,
                )
                if (filePanel != null) {
                    key(filePanel) {
                        FileTransferPanel(graph, filePanel, (session as? SessionState.SignedIn)?.currentDeviceId, isZh)
                    }
                }
            }
        }
    }
}

@Composable
private fun AuthDestination(
    graph: AnkiAppGraph,
    pendingEmail: String?,
    isZh: Boolean,
    onToggleLanguage: () -> Unit,
    darkTheme: Boolean,
    onToggleTheme: () -> Unit,
    scope: CoroutineScope,
    proxyActive: Boolean,
    proxyDegraded: Boolean,
    onOpenProxySettings: () -> Unit,
) {
    val store =
        remember(graph, pendingEmail) {
            AuthStore(
                registerAccount = graph.registerAccount,
                verifyEmail = graph.verifyEmail,
                login = graph.login,
                initialPendingEmail = pendingEmail,
                initialIsZh = isZh,
                scope = scope,
                requestSliderCaptcha = graph.requestSliderCaptcha,
                verifySliderCaptcha = graph.verifySliderCaptcha,
            )
        }
    DisposableEffect(store) { onDispose { store.close() } }
    AuthScreen(
        store = store,
        isZh = isZh,
        onToggleLanguage = onToggleLanguage,
        darkTheme = darkTheme,
        onToggleTheme = onToggleTheme,
        proxyActive = proxyActive,
        proxyDegraded = proxyDegraded,
        onOpenProxySettings = onOpenProxySettings,
    )
}

@Composable
private fun DevicesDestination(
    graph: AnkiAppGraph,
    state: SessionState.SignedIn,
    filePanel: FilePanelState?,
    deviceConnections: DeviceConnections?,
    platformSettings: (@Composable () -> Unit)?,
    isZh: Boolean,
    onToggleLanguage: () -> Unit,
    darkTheme: Boolean,
    onToggleTheme: () -> Unit,
    qualityPreset: VideoQualityPreset,
    onQualityPresetChanged: (VideoQualityPreset) -> Unit,
    autoClipboard: Boolean,
    onAutoClipboardChanged: (Boolean) -> Unit,
    orientationLock: String,
    onOrientationLockChanged: (String) -> Unit,
    displayScaleMode: String,
    onDisplayScaleModeChanged: (String) -> Unit,
    proxySummary: String,
    proxyDegraded: Boolean,
    onOpenProxySettings: () -> Unit,
    onRetryProxy: () -> Unit,
    scope: CoroutineScope,
) {
    val store =
        remember(graph, state.serverUrl, state.user.id, state.authenticationEpoch) {
            DevicesStore(
                user = state.user,
                initialCurrentDeviceId = state.currentDeviceId,
                observeDevices = graph.observeDevices,
                ensureCurrentDevice = graph.ensureCurrentDevice,
                refreshDevices = graph.refreshDevices,
                heartbeatDevice = graph.heartbeatDevice,
                revokeDevice = graph.revokeDevice,
                logout = graph.logout,
                observeHostStatus = graph.observeHostStatus,
                configureHostAgent = graph.configureHostAgent,
                deviceConnections = deviceConnections,
                initialTrackpadSensitivity = graph.clientPreferences.trackpadSensitivity,
                onTrackpadSensitivityChanged = { graph.clientPreferences.trackpadSensitivity = it },
                canHostLocally = graph.hostIntegration.canHostLocally,
                rotateConnectCode = graph.rotateConnectCode,
                setAllowCodeConnect = graph.setAllowCodeConnect,
                readRemark = { id -> graph.clientPreferences.deviceRemark(state.serverUrl, state.user.id, id) },
                writeRemark = { id, text -> graph.clientPreferences.setDeviceRemark(state.serverUrl, state.user.id, id, text) },
                scope = scope,
            )
        }
    DisposableEffect(store) { onDispose { store.close() } }
    val fileBoard =
        filePanel
            ?.center
            ?.board
            ?.collectAsState()
            ?.value
    val hostAccessSaveState by graph.hostAccessSaveState.collectAsState()
    DevicesScreen(
        store = store,
        hostAccessSaveState = hostAccessSaveState,
        transferCount = fileBoard?.tasks?.count { !it.finished },
        onTransfer = { filePanel?.show(it) },
        platformSettings = platformSettings,
        isZh = isZh,
        onToggleLanguage = onToggleLanguage,
        darkTheme = darkTheme,
        onToggleTheme = onToggleTheme,
        onRequestScreenCapture = graph.hostIntegration.onRequestScreenCapture,
        onOpenAccessibilitySettings = graph.hostIntegration.onOpenAccessibilitySettings,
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

@Composable
private fun sessionPeerPlatform(graph: AnkiAppGraph, peerId: String?): io.github.ankidesk.domain.device.DevicePlatform? {
    val knownDevices by remember(graph) { graph.observeDevices() }.collectAsState(initial = emptyList())
    LaunchedEffect(peerId) {
        if (peerId != null && knownDevices.none { it.id == peerId }) {
            try {
                graph.refreshDevices()
            } catch (_: io.github.ankidesk.domain.auth.AnkiException) {
                // Keep the authenticated session usable if the optional device label cannot be refreshed.
            }
        }
    }
    return knownDevices.firstOrNull { it.id == peerId }?.platform
}

@Composable
private fun rememberSessionStore(graph: AnkiAppGraph, scope: CoroutineScope): SessionStore {
    val store =
        remember(graph) {
            SessionStore(
                observeRemoteSession = graph.observeRemoteSession,
                sendRemoteInput = graph.sendRemoteInput,
                disconnectRemoteSession = graph.disconnectRemoteSession,
                defaultTrackpad = graph.clientPreferences.trackpad ?: defaultTrackpadInput(),
                onInputModeChanged = { graph.clientPreferences.trackpad = it == SessionInputMode.Trackpad },
                retryRemoteSession = graph.retryRemoteSession,
                selectDisplay = graph::selectDisplay,
                trackpadSensitivity = graph.clientPreferences.trackpadSensitivity,
                initialScaleMode = DisplayScaleMode.fromKey(graph.clientPreferences.displayScaleMode),
                onScaleModeChanged = { graph.clientPreferences.displayScaleMode = it.prefKey },
                scope = scope,
            )
        }
    DisposableEffect(store) {
        onDispose { store.close() }
    }
    return store
}

@Composable
private fun SessionDestination(
    graph: AnkiAppGraph,
    videoSink: io.github.ankidesk.webrtc.RemoteVideoSink?,
    isZh: Boolean,
    scope: CoroutineScope,
    remote: RemoteSessionState,
    deviceConnections: DeviceConnections?,
    nativePinches: Flow<Float>?,
    exchange: SessionExchange?,
    files: FilePanelState?,
    useFloatingBall: Boolean = false,
    foregroundTick: Int = 0,
    autoClipboard: Boolean? = null,
    onToggleAutoClipboard: ((Boolean) -> Unit)? = null,
    onQualityPresetSelected: ((VideoQualityPreset) -> Unit)? = null,
    orientationLock: String? = null,
    onOrientationLockChanged: ((String) -> Unit)? = null,
    pointerCaptureEnabled: Boolean = false,
    onTogglePointerCapture: ((Boolean) -> Unit)? = null,
    bindCapturedPointerSink: ((CapturedPointerSink?) -> Unit) = {},
    backMenuToggleTick: Int = 0,
) {
    val peerPlatform = remote.peerPlatform ?: sessionPeerPlatform(graph, remote.peerDeviceId)
    val store = rememberSessionStore(graph, scope)
    DisposableEffect(store) {
        val sink =
            object : CapturedPointerSink {
                override fun move(deltaNormX: Float, deltaNormY: Float) {
                    store.dispatch(SessionIntent.TrackpadMove(deltaNormX, deltaNormY))
                }

                override fun button(button: RemoteMouseButton, down: Boolean) {
                    val current = store.state.value
                    store.dispatch(SessionIntent.MouseButton(button, down, current.cursorX, current.cursorY))
                }

                override fun scroll(deltaX: Float, deltaY: Float) {
                    store.dispatch(SessionIntent.TrackpadScroll(deltaX, deltaY))
                }
            }
        bindCapturedPointerSink(sink)
        onDispose { bindCapturedPointerSink(null) }
    }
    val target = remote.peerDeviceId?.let { DeviceConnectionTarget(it, remote.peerDeviceName, remote.displayCount) }
    val retryPassword: ((String, Boolean, ConnectionPasswordKind) -> Unit)? =
        when {
            deviceConnections == null -> {
                null
            }

            remote.targetConnectCode.isNotBlank() -> {
                { password, remember, _ ->
                    scope.launch {
                        deviceConnections.connectByCode(remote.targetConnectCode, password, remember, remote.peerDeviceId.orEmpty())
                    }
                }
            }

            target != null -> {
                { password, remember, kind ->
                    scope.launch { deviceConnections.connect(target, password, remember, remote.forceRelay, kind) }
                }
            }

            else -> {
                null
            }
        }
    var showExchange by remember(exchange) { mutableStateOf(false) }
    val pending = exchange?.pending?.collectAsState()?.value
    val received = exchange?.received?.collectAsState()?.value
    LaunchedEffect(exchange, pending?.id) {
        if (pending != null) store.dispatch(SessionIntent.SetToolbarExpanded(true))
    }
    val transferButton: (@Composable () -> Unit)? =
        if (exchange == null && files == null) {
            null
        } else {
            {
                if (files != null) {
                    AnkiButton(if (isZh) "文件" else "Files", {
                        files.show(remote.peerDeviceId, remote.targetConnectCode)
                    }, Modifier.heightIn(min = 48.dp), variant = AnkiButtonVariant.Secondary)
                }
                val label = if (isZh) "剪贴板" else "Clipboard"
                if (exchange != null) {
                    AnkiButton(
                        if (pending != null || received != null) "$label •" else label,
                        { showExchange = true },
                        modifier = Modifier.heightIn(min = 48.dp),
                        variant = AnkiButtonVariant.Secondary,
                    )
                }
            }
        }
    SessionScreen(
        store = store,
        videoSink = videoSink,
        isZh = isZh,
        modifier = Modifier.onPreviewKeyEvent { event -> files?.key(event, remote.peerDeviceId) == true },
        canRememberPassword = deviceConnections?.canRememberPassword == true,
        onRetryPassword = retryPassword,
        nativePinches = nativePinches,
        peerPlatform = peerPlatform,
        exchange = transferButton,
        exchangeAlert = pending != null || received != null,
        useFloatingBall = useFloatingBall,
        onQualityPresetSelected = onQualityPresetSelected,
        autoClipboard = autoClipboard,
        onToggleAutoClipboard = onToggleAutoClipboard,
        orientationLock = orientationLock,
        onOrientationLockChanged = onOrientationLockChanged,
        pointerCaptureEnabled = pointerCaptureEnabled,
        onTogglePointerCapture = onTogglePointerCapture,
        backMenuToggleTick = backMenuToggleTick,
    )
    if (exchange != null && remote.phase == RemoteSessionPhase.Active) {
        key(exchange) {
            if (clipboardSupported) {
                AutoClipboardEffect(exchange, autoClipboard ?: graph.clientPreferences.autoClipboard, foregroundTick = foregroundTick)
            }
            ExchangePanel(exchange, isZh, Modifier, showExchange) { showExchange = false }
        }
    }
}

@Composable
private fun rememberDeviceConnections(graph: AnkiAppGraph, signedIn: SessionState.SignedIn?): DeviceConnections? =
    remember(graph, signedIn?.serverUrl, signedIn?.user?.id, signedIn?.authenticationEpoch) {
        signedIn?.let(graph::deviceConnections)
    }

@Composable
private fun LoadingDestination() {
    Box(
        modifier = Modifier.fillMaxSize().background(AnkiTheme.colors.background),
        contentAlignment = Alignment.Center,
    ) {
        AnkiCard { AnkiText("AnkiDesk", style = AnkiTheme.typography.title) }
    }
}

private fun persistLanguage(preferences: ClientPreferences, chinese: Boolean): Boolean {
    preferences.language = if (chinese) "zh" else "en"
    return chinese
}
