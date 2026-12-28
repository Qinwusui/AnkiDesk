package io.github.ankidesk.ui.app

import androidx.compose.runtime.*
import androidx.compose.ui.window.ComposeUIViewController
import kotlinx.coroutines.*
import kotlinx.coroutines.flow.*
import platform.UIKit.UIViewController
import io.github.ankidesk.data.AnkiDataContainer
import io.github.ankidesk.data.IosProxyBridge
import io.github.ankidesk.data.IosProxyBridgeHolder
import io.github.ankidesk.data.IosProxyStore
import platform.Foundation.NSURLSessionConfiguration
import io.github.ankidesk.domain.auth.SessionState
import io.github.ankidesk.domain.auth.SliderTrailPoint
import io.github.ankidesk.domain.session.ProxyConfig
import io.github.ankidesk.domain.session.ProxyMode
import io.github.ankidesk.domain.session.RemoteSessionPhase
import io.github.ankidesk.feature.auth.AuthStore
import io.github.ankidesk.feature.auth.AuthMode
import io.github.ankidesk.feature.auth.AuthIntent
import io.github.ankidesk.feature.devices.DevicesStore
import io.github.ankidesk.feature.devices.DevicesIntent
import io.github.ankidesk.feature.session.LocalSessionOverlay
import io.github.ankidesk.feature.session.SessionIntent
import io.github.ankidesk.ui.designsystem.AnkiAppRoot

class IosDevice(val id: String, val name: String, val original: String, val platform: String, val online: Boolean, val local: Boolean)
class IosCaptchaChallenge(
    val challengeId: String,
    val width: Int,
    val height: Int,
    val pieceSize: Int,
    val y: Int,
    val bgPng: String,
    val piecePng: String,
)
class IosAccount(
    val mode: String,
    val email: String,
    val busy: Boolean,
    val message: String?,
    val cooldownSeconds: Int = 0,
    val captcha: IosCaptchaChallenge? = null,
    val captchaLoading: Boolean = false,
    val captchaError: String? = null,
)
class IosDevices(val rows: List<IosDevice>, val loading: Boolean, val issue: String?)
class IosProxyState(
    val mode: String,
    val host: String,
    val port: Int,
    val username: String,
    val hasPassword: Boolean,
    val degraded: Boolean,
    val testing: Boolean,
)
class IosProxyTestResult(
    val controlOk: Boolean,
    val controlMs: Int,
    val controlError: String?,
    val relayOk: Boolean,
    val relayMs: Int,
    val relayError: String?,
)

interface IosObserver {
    fun account(value: IosAccount)
    fun devices(value: IosDevices)
    fun session(phase: String)
    fun floating(visible: Boolean)
    fun transfers(available: Boolean, pending: Boolean)
    fun proxy(value: IosProxyState)
}

/** One graph per app, not per SwiftUI redraw or presentation. */
class IosClient(media: IosMedia, private val observer: IosObserver) {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main.immediate)
    private val prefs = IosClientPreferences()
    private val graph: AnkiAppGraph
    private var auth: AuthStore? = null
    private var devices: DevicesStore? = null
    private var overlay: ((SessionIntent) -> Unit)? = null
    private var foreground by mutableStateOf(true)
    private var foregroundTick by mutableIntStateOf(0)
    val chinese get() = prefs.language?.let { it == "zh" } ?: isSystemChinese()
    var sensitivity: Int
        get() = prefs.trackpadSensitivity
        set(value) { prefs.trackpadSensitivity = value }
    var quality: String
        get() = prefs.qualityPreset
        set(value) { prefs.qualityPreset = value }
    var language: String?
        get() = prefs.language
        set(value) { prefs.language = value; auth?.dispatch(AuthIntent.SetLocale(chinese)) }
    var theme: String?
        get() = prefs.theme
        set(value) { prefs.theme = value }

    init {
        iosMedia = media
        IosProxyBridgeHolder.bridge =
            object : IosProxyBridge {
                override fun configureSession(
                    config: NSURLSessionConfiguration,
                    mode: String,
                    host: String,
                    port: Int,
                    username: String,
                    password: String,
                ) = media.configureSession(config, mode, host, port, username, password)

                override fun probeTurnTls(
                    host: String,
                    port: Int,
                    mode: String,
                    proxyHost: String,
                    proxyPort: Int,
                    username: String,
                    password: String,
                    timeoutMs: Int,
                    completion: (Boolean, Long, String?) -> Unit,
                ) = media.probeTurnTls(host, port, mode, proxyHost, proxyPort, username, password, timeoutMs, completion)
            }
        graph =
            createAnkiAppGraph(
                AnkiDataContainer(
                    database = createPlatformDatabase(),
                    sessionStore = createPlatformSessionStore(),
                    proxyStore = IosProxyStore(),
                ),
                clientPreferences = prefs,
            )
        scope.launch {
            graph.proxyState.collect { st ->
                observer.proxy(
                    IosProxyState(
                        mode = st.saved.mode.wire,
                        host = st.saved.host,
                        port = st.saved.port,
                        username = st.saved.username,
                        hasPassword = st.saved.hasPassword,
                        degraded = st.degraded,
                        testing = st.testing,
                    ),
                )
            }
        }
        scope.launch {
            graph.observeSession().distinctUntilChangedBy { (it as? SessionState.SignedIn)?.authenticationEpoch }.collectLatest { state ->
                if (state is SessionState.SignedIn) signedIn(state) else signedOut(state)
            }
        }
        scope.launch {
            val remote = graph.observeRemoteSession()
            remote.collect { state ->
                val owner = graph.authorizationReady.value
                val id = state.peerDeviceId
                prefs.clipboardScope = if (owner != null && !id.isNullOrBlank()) connectionPasswordScope(owner.serverUrl, owner.user.id, id) else null
            }
        }
        scope.launch { graph.observeRemoteSession().map { it.phase }.distinctUntilChanged().collect { observer.session(it.name) } }
        scope.launch {
            graph.transfers.collectLatest { center ->
                if (center == null) observer.transfers(false, false) else center.board.map { b ->
                    b.tasks.any { it.phase == TransferPhase.ReceivingOffer || it.phase == TransferPhase.ConfirmTarget }
                }.distinctUntilChanged().collect { observer.transfers(true, it) }
            }
        }
    }

    private suspend fun signedOut(state: SessionState) {
        observer.devices(IosDevices(emptyList(), false, null))
        val store =
            AuthStore(
                registerAccount = graph.registerAccount,
                verifyEmail = graph.verifyEmail,
                login = graph.login,
                initialPendingEmail = (state as? SessionState.VerificationPending)?.email,
                initialIsZh = chinese,
                scope = scope,
                requestSliderCaptcha = graph.requestSliderCaptcha,
                verifySliderCaptcha = graph.verifySliderCaptcha,
            )
        auth = store
        try {
            store.state.collect {
                observer.account(
                    IosAccount(
                        mode = it.mode.name,
                        email = it.email,
                        busy = it.busy,
                        message = it.errorMessage ?: it.infoMessage,
                        cooldownSeconds = it.cooldownSeconds,
                        captcha = it.captchaChallenge?.let { ch ->
                            IosCaptchaChallenge(ch.challengeId, ch.width, ch.height, ch.pieceSize, ch.y, ch.bgPng, ch.piecePng)
                        },
                        captchaLoading = it.captchaLoading,
                        captchaError = it.captchaError,
                    ),
                )
            }
        } finally { auth = null; store.close() }
    }

    private suspend fun signedIn(owner: SessionState.SignedIn) {
        observer.account(IosAccount("SignedIn", owner.user.email, false, null))
        val store = DevicesStore(owner.user, owner.currentDeviceId, graph.observeDevices, graph.ensureCurrentDevice,
            graph.refreshDevices, graph.heartbeatDevice, graph.revokeDevice, graph.logout,
            deviceConnections = graph.deviceConnections(owner), scope = scope,
            readRemark = { prefs.deviceRemark(owner.serverUrl, owner.user.id, it) },
            writeRemark = { id, text -> prefs.setDeviceRemark(owner.serverUrl, owner.user.id, id, text) })
        devices = store
        store.dispatch(DevicesIntent.Start)
        try {
            store.state.collect { state ->
                observer.devices(IosDevices(state.devices.map {
                    IosDevice(it.id, state.displayName(it), it.name, it.platform.wireName, it.online, it.id == state.currentDeviceId)
                }, state.loading, state.issue?.name))
            }
        } finally { devices = null; store.close() }
    }

    fun mode(name: String) { auth?.dispatch(AuthIntent.SetMode(AuthMode.valueOf(name))) }
    fun submit(email: String, password: String, code: String) {
        auth?.apply {
            dispatch(AuthIntent.UpdateEmail(email)); dispatch(AuthIntent.UpdatePassword(password))
            dispatch(AuthIntent.UpdateCode(code)); dispatch(AuthIntent.Submit)
        }
    }
    fun submitCaptcha(x: Int, durationMs: Long, trailCsv: String) {
        val points =
            trailCsv
                .split(';')
                .mapNotNull { seg ->
                    val p = seg.split(',')
                    if (p.size == 3) {
                        val dx = p[0].toIntOrNull()
                        val dy = p[1].toIntOrNull()
                        val dt = p[2].toIntOrNull()
                        if (dx != null && dy != null && dt != null) SliderTrailPoint(dx, dy, dt) else null
                    } else {
                        null
                    }
                }
        auth?.dispatch(AuthIntent.SubmitCaptcha(x, durationMs, points))
    }
    fun refreshCaptcha() { auth?.dispatch(AuthIntent.RefreshCaptcha) }
    fun dismissCaptcha() { auth?.dispatch(AuthIntent.DismissCaptcha) }
    fun refresh() { devices?.dispatch(DevicesIntent.Refresh) }
    fun signOut() { devices?.dispatch(DevicesIntent.SignOut) }
    fun revoke(id: String) { devices?.dispatch(DevicesIntent.RevokeDevice(id)) }
    fun remark(id: String, text: String) { devices?.dispatch(DevicesIntent.SetDeviceRemark(id, text)) }
    fun forget(id: String) { devices?.dispatch(DevicesIntent.SavedPassword(id, true)) }
    fun connectCode(code: String) { devices?.dispatch(DevicesIntent.ConnectByCode(code)) }
    fun connect(id: String, relay: Boolean) {
        val state = devices?.state?.value ?: return
        val target = state.devices.firstOrNull { it.id == id && it.online && it.platform.canBeControlled && id != state.currentDeviceId } ?: return
        devices?.dispatch(DevicesIntent.SetForceRelay(relay))
        devices?.dispatch(DevicesIntent.ConnectDevice(id, state.displayName(target), ""))
    }
    fun active(value: Boolean) {
        if (value && !foreground) foregroundTick++
        foreground = value
        if (!value) {
            overlay?.invoke(SessionIntent.ReleaseInputs)
            graph.controllerExchange.value?.setAutoSync(false)
        }
    }
    fun disconnect() { scope.launch { graph.disconnectRemoteSession() } }
    fun menu() { overlay?.invoke(SessionIntent.SetToolbarExpanded(true)) }
    fun keyboard() { overlay?.invoke(SessionIntent.SetFullKeyboardVisible(true)) }
    fun hasActiveSession(): Boolean = graph.hasActiveProxyWork()
    fun testProxy(
        mode: String,
        host: String,
        port: Int,
        username: String,
        password: String,
        keepSavedPassword: Boolean,
        result: (IosProxyTestResult) -> Unit,
    ) {
        val draft = ProxyConfig(ProxyMode.fromWire(mode), host.trim(), port, username, password, password.isNotEmpty() || keepSavedPassword)
        scope.launch {
            val r = graph.testProxy(draft, keepSavedPassword)
            result(IosProxyTestResult(r.controlOk, r.controlMs, r.controlError, r.relayOk, r.relayMs, r.relayError))
        }
    }
    fun saveProxy(
        mode: String,
        host: String,
        port: Int,
        username: String,
        password: String,
        keepSavedPassword: Boolean,
        result: (Boolean) -> Unit,
    ) {
        val parsedMode = ProxyMode.fromWire(mode)
        val draft =
            if (parsedMode.isManual) {
                ProxyConfig(parsedMode, host.trim(), port, username, password, password.isNotEmpty() || keepSavedPassword)
            } else {
                ProxyConfig(mode = parsedMode)
            }
        scope.launch {
            result(graph.applyProxyConfig(draft, keepSavedPassword && parsedMode.isManual))
        }
    }
    fun retryProxy() { scope.launch { graph.retryProxy() } }
    fun filesView(peer: String, dismiss: () -> Unit): UIViewController = ComposeUIViewController {
        val center by graph.transfers.collectAsState()
        val owner by graph.authorizationReady.collectAsState()
        val signedIn = owner?.takeIf { it.currentDeviceId != null } ?: return@ComposeUIViewController
        CompositionLocalProvider(LocalTransferNamespace provides transferNamespace(signedIn), LocalAppChinese provides chinese) {
            AnkiAppRoot(darkTheme = prefs.theme?.let { it == "dark" } ?: androidx.compose.foundation.isSystemInDarkTheme()) {
                val panel = rememberFilePanel(center) ?: return@AnkiAppRoot
                var opened by remember { mutableStateOf(false) }
                LaunchedEffect(panel) { panel.show(peer.ifBlank { null }); opened = true }
                LaunchedEffect(panel.visible, opened) { if (opened && !panel.visible) dismiss() }
                FileTransferPanel(graph, panel, signedIn.currentDeviceId, chinese)
            }
        }
    }
    fun sessionView(): UIViewController = ComposeUIViewController {
        val remote by graph.observeRemoteSession().collectAsState()
        if (remote.phase != RemoteSessionPhase.Idle) {
            val owner by graph.authorizationReady.collectAsState()
            val namespace = owner?.takeIf { it.currentDeviceId != null }?.let(::transferNamespace).orEmpty()
            CompositionLocalProvider(LocalTransferNamespace provides namespace, LocalSessionOverlay provides { visible, send ->
                overlay = send
                observer.floating(visible)
            }) {
                key(remote.peerDeviceId) { SessionHostApp(graph, foregroundTick = foregroundTick, clipboardForeground = foreground) }
            }
        }
    }
}
