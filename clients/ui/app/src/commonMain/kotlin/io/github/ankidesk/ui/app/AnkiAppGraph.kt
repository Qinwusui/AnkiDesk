package io.github.ankidesk.ui.app

import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.remember
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.awaitCancellation
import kotlinx.coroutines.cancel
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.collectLatest
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import org.koin.core.KoinApplication
import org.koin.dsl.koinApplication
import org.koin.dsl.module
import io.github.ankidesk.data.AnkiDataContainer
import io.github.ankidesk.domain.auth.AuthRepository
import io.github.ankidesk.domain.auth.LoginUseCase
import io.github.ankidesk.domain.auth.LogoutUseCase
import io.github.ankidesk.domain.auth.ObserveSessionUseCase
import io.github.ankidesk.domain.auth.RegisterAccountUseCase
import io.github.ankidesk.domain.auth.RequestSliderCaptchaUseCase
import io.github.ankidesk.domain.auth.SessionState
import io.github.ankidesk.domain.auth.UpdateServerUrlUseCase
import io.github.ankidesk.domain.auth.VerifyEmailUseCase
import io.github.ankidesk.domain.auth.VerifySliderCaptchaUseCase
import io.github.ankidesk.domain.device.DeviceRepository
import io.github.ankidesk.domain.device.EnsureCurrentDeviceUseCase
import io.github.ankidesk.domain.device.HeartbeatDeviceUseCase
import io.github.ankidesk.domain.device.ObserveDevicesUseCase
import io.github.ankidesk.domain.device.RefreshDevicesUseCase
import io.github.ankidesk.domain.device.RevokeDeviceUseCase
import io.github.ankidesk.domain.device.RotateConnectCodeUseCase
import io.github.ankidesk.domain.device.SetAllowCodeConnectUseCase
import io.github.ankidesk.domain.session.ConfigureHostAgentUseCase
import io.github.ankidesk.domain.session.ConnectToDeviceUseCase
import io.github.ankidesk.domain.session.DisconnectRemoteSessionUseCase
import io.github.ankidesk.domain.session.HostAgentController
import io.github.ankidesk.domain.session.ObserveHostStatusUseCase
import io.github.ankidesk.domain.session.ObserveRemoteSessionUseCase
import io.github.ankidesk.domain.session.ProxyConfig
import io.github.ankidesk.domain.session.ProxyRuntimeState
import io.github.ankidesk.domain.session.ProxyTestResult
import io.github.ankidesk.domain.session.RemoteControlController
import io.github.ankidesk.domain.session.RemoteSessionPhase
import io.github.ankidesk.domain.session.RetryRemoteSessionUseCase
import io.github.ankidesk.domain.session.SendRemoteInputUseCase
import io.github.ankidesk.domain.session.SignalingService
import io.github.ankidesk.domain.session.VideoQualityPreset
import io.github.ankidesk.session.DefaultRemoteSessionManager
import io.github.ankidesk.session.FileTransport
import io.github.ankidesk.signaling.KtorSignalingService
import io.github.ankidesk.webrtc.RemoteVideoSink
import io.github.ankidesk.webrtc.WebRtcEngine

class AnkiAppGraph internal constructor(
    private val container: AnkiDataContainer,
    private val koinApp: KoinApplication,
    private val webrtcEngine: WebRtcEngine,
    private val sessionManager: DefaultRemoteSessionManager,
    private val sessionScope: CoroutineScope,
    val hostIntegration: PlatformHostIntegration,
    val clientPreferences: ClientPreferences = createPlatformClientPreferences(),
    private val hostConfiguration: HostConfigurationLifecycle? = null,
    private val hostAccessPreferences: HostAccessPreferences,
    private val passwordVault: Lazy<ConnectionPasswordVault?> = lazy { null },
) {
    constructor(
        container: AnkiDataContainer,
        koinApp: KoinApplication,
        webrtcEngine: WebRtcEngine,
        sessionManager: DefaultRemoteSessionManager,
        sessionScope: CoroutineScope,
        hostIntegration: PlatformHostIntegration,
        clientPreferences: ClientPreferences = createPlatformClientPreferences(),
        hostConfiguration: HostConfigurationLifecycle? = null,
    ) : this(
        container,
        koinApp,
        webrtcEngine,
        sessionManager,
        sessionScope,
        hostIntegration,
        clientPreferences,
        hostConfiguration,
        HostAccessPreferences({ null }, sessionScope),
    )

    internal suspend fun selectDisplay(sessionId: String, index: Int) = sessionManager.selectDisplay(sessionId, index)

    internal val controllerExchange get() = sessionManager.controllerExchange
    internal val hostExchange get() = sessionManager.hostExchange

    private val koin = koinApp.koin
    val observeSession: ObserveSessionUseCase get() = koin.get()
    val registerAccount: RegisterAccountUseCase get() = koin.get()
    val requestSliderCaptcha: RequestSliderCaptchaUseCase get() = koin.get()
    val verifySliderCaptcha: VerifySliderCaptchaUseCase get() = koin.get()
    val verifyEmail: VerifyEmailUseCase get() = koin.get()
    val login: LoginUseCase get() = koin.get()
    val logout: LogoutUseCase get() = koin.get()
    val updateServerUrl: UpdateServerUrlUseCase get() = koin.get()
    val observeDevices: ObserveDevicesUseCase get() = koin.get()
    val ensureCurrentDevice: EnsureCurrentDeviceUseCase get() = koin.get()
    val refreshDevices: RefreshDevicesUseCase get() = koin.get()
    val heartbeatDevice: HeartbeatDeviceUseCase get() = koin.get()
    val revokeDevice: RevokeDeviceUseCase get() = koin.get()
    val rotateConnectCode: RotateConnectCodeUseCase get() = koin.get()
    val setAllowCodeConnect: SetAllowCodeConnectUseCase get() = koin.get()
    val signalingService: SignalingService get() = koin.get()
    val observeRemoteSession: ObserveRemoteSessionUseCase get() = koin.get()
    val connectToDevice: ConnectToDeviceUseCase get() = koin.get()
    val retryRemoteSession: RetryRemoteSessionUseCase get() = koin.get()
    val sendRemoteInput: SendRemoteInputUseCase get() = koin.get()
    val disconnectRemoteSession: DisconnectRemoteSessionUseCase get() = koin.get()
    val observeHostStatus: ObserveHostStatusUseCase get() = koin.get()
    val configureHostAgent: ConfigureHostAgentUseCase get() = koin.get()
    val remoteVideoSink: StateFlow<RemoteVideoSink?> get() = sessionManager.remoteVideoSink

    internal val restoreRequired get() = hostAccessPreferences.restoreRequired
    internal val hostAccessSaveState get() = hostAccessPreferences.saveState
    val proxyState: StateFlow<ProxyRuntimeState> get() = container.proxyManager.state

    fun hasActiveProxyWork(): Boolean =
        sessionManager.sessionState.value.phase != RemoteSessionPhase.Idle ||
            sessionManager.hostStatus.value.activeSessionId != null ||
            (transferState.value?.board?.value?.tasks?.any { !it.finished } == true)

    suspend fun testProxy(draft: ProxyConfig, keepSavedPassword: Boolean): ProxyTestResult =
        container.proxyManager.testConnection(
            draft = draft,
            keepSavedPassword = keepSavedPassword,
            serverUrl = authorizationReadyFlow.value?.serverUrl ?: container.currentServerUrl(),
        )

    suspend fun applyProxyConfig(draft: ProxyConfig, keepSavedPassword: Boolean): Boolean {
        if (!container.proxyManager.canApply(draft, keepSavedPassword)) return false
        if (hasActiveProxyWork()) {
            runCatching { sessionManager.disconnect("proxy_changed") }
            if (sessionManager.hostStatus.value.activeSessionId != null) {
                runCatching { sessionManager.disconnectActiveHostSession() }
            }
        }
        return container.proxyManager.applyConfig(draft, keepSavedPassword)
    }

    suspend fun retryProxy(): ProxyTestResult =
        container.proxyManager.retry(authorizationReadyFlow.value?.serverUrl ?: container.currentServerUrl())

    internal suspend fun restoreHostPassword() =
        withContext(Dispatchers.Default) {
            val owner = authorizationReady.value ?: return@withContext
            if (!restoreRequired.value) return@withContext
            hostAccessPreferences.restore(owner, requested = true) { password, required ->
                sessionManager.restoreHostAccessPolicy(password, required)
            }
        }

    private val shutdownMutex = Mutex()
    private var closed = false
    private val authorizationReadyFlow = MutableStateFlow<SessionState.SignedIn?>(null)
    val authorizationReady: StateFlow<SessionState.SignedIn?> get() = authorizationReadyFlow
    private val observedSession = MutableStateFlow<SessionState>(SessionState.Loading)
    private val transferState = MutableStateFlow<TransferCenter?>(null)
    internal val transfers: StateFlow<TransferCenter?> get() = transferState
    private val authorizationJob: Job

    init {
        sessionScope.launch {
            authorizationReady.collectLatest { owner ->
                if (owner?.currentDeviceId == null || owner.serverUrl.substringBefore(':') !in setOf("https", "wss")) return@collectLatest
                val files =
                    FileTransport(
                        signaling = signalingService,
                        engine = webrtcEngine,
                        localId = container::currentDeviceId,
                        proxyActive = { container.proxyManager.effectiveProxy().isNonDirect },
                    )
                val center =
                    runCatching {
                        createTransferCenter(
                            owner = owner,
                            transport = files,
                            parent = this,
                            remoteLatency = {
                                val remote = sessionManager.sessionState.value
                                when {
                                    remote.sessionId != null -> remote.roundTripTimeMillis?.toLong() ?: 80L
                                    sessionManager.hostStatus.value.activeSessionId != null -> 80L
                                    else -> null
                                }
                            },
                            defaultDestination = { clientPreferences.customDownloadUri },
                        )
                    }.getOrNull() ?: return@collectLatest
                transferState.value = center
                try {
                    awaitCancellation()
                } finally {
                    transferState.compareAndSet(center, null)
                    center.close()
                }
            }
        }
        hostIntegration.bindReadinessListener?.invoke { configureHostAgent.refreshReadiness() }
        authorizationJob =
            observeSessionAuthorization(
                container.authRepository.observeSession(),
                sessionScope,
                signalingService,
                onStateObserved = {
                    observedSession.value = it
                    val ready = authorizationReadyFlow.value
                    if (it !is SessionState.Loading && !(it as? SessionState.SignedIn).sameAuthorization(ready)) {
                        authorizationReadyFlow.value = null
                    }
                    if (it is SessionState.SignedIn && it.sameAuthorization(ready) && ready?.currentDeviceId != it.currentDeviceId) {
                        authorizationReadyFlow.value = it
                    }
                    hostAccessPreferences.observe(it)
                    hostConfiguration?.onSessionObserved(it)
                },
                onAuthorizationReady = {
                    hostAccessPreferences.restore(it, apply = sessionManager::restoreHostAccessPolicy)
                    hostConfiguration?.onAuthorizationReady(it)
                    val latest = observedSession.value as? SessionState.SignedIn
                    if (latest.sameAuthorization(it)) authorizationReadyFlow.value = latest
                },
            ) {
                sessionManager.stopHostingAndClearPassword()
                sessionManager.disconnect("authorization_lost")
            }
    }

    suspend fun connectByCode(connectCode: String, password: String = ""): Boolean {
        val auth = authorizationReadyFlow.value ?: return false
        return deviceConnections(auth).connectByCode(connectCode, password, remember = false)
    }

    internal fun deviceConnections(auth: SessionState.SignedIn) =
        AppDeviceConnections(
            server = auth.serverUrl,
            accountId = auth.user.id,
            vault = runCatching { passwordVault.value }.getOrNull(),
            stillAuthorized = { (observedSession.value as? SessionState.SignedIn).sameAuthorization(auth) },
            start = { target, password, forceRelay, kind, usedSavedPassword, onPasswordResult ->
                sessionManager.connectDisplays(
                    deviceId = target.id,
                    deviceName = target.name,
                    password = password,
                    forceRelay = forceRelay,
                    passwordKind = kind,
                    onPasswordResult = onPasswordResult,
                    displays = target.displays,
                    qualityPreset = VideoQualityPreset.fromKey(clientPreferences.qualityPreset),
                    usedSavedPassword = usedSavedPassword,
                )
            },
            startByCode = { connectCode, password, usedSavedPassword, onPasswordResult ->
                sessionManager.connectByCode(
                    connectCode = connectCode,
                    password = password,
                    onPasswordResult = onPasswordResult,
                    qualityPreset = VideoQualityPreset.fromKey(clientPreferences.qualityPreset),
                    usedSavedPassword = usedSavedPassword,
                )
            },
        )

    /** Intentional exit sends both peer ends and awaits native host teardown before signaling stops. */
    suspend fun shutdown() =
        shutdownMutex.withLock {
            if (!closed) {
                try {
                    authorizationJob.stopSessionAuthorizationEffects()
                    hostConfiguration?.finish()
                } finally {
                    try {
                        authorizationJob.cancelAndJoin()
                    } finally {
                        shutdownOwnedSessions(
                            { sessionManager.disconnect("user_disconnect") },
                            sessionManager::stopHostingAndClearPassword,
                            ::close,
                        )
                    }
                }
            }
        }

    fun close() {
        if (closed) return
        closed = true
        hostIntegration.bindReadinessListener?.invoke(null)
        transferState.value?.close()
        signalingService.stop()
        sessionScope.cancel()
        webrtcEngine.dispose()
        container.close()
        koinApp.close()
    }
}

fun createAnkiAppGraph(
    container: AnkiDataContainer,
    webrtcEngine: WebRtcEngine = createPlatformWebRtcEngine(container.proxyManager::effectiveProxy),
    hostIntegration: PlatformHostIntegration = createPlatformHostIntegration(),
    hostConfiguration: HostConfigurationLifecycle? = null,
    persistPasswords: Boolean = true,
    clientPreferences: ClientPreferences = createPlatformClientPreferences(),
): AnkiAppGraph {
    val sessionScope = CoroutineScope(SupervisorJob() + Dispatchers.Default)
    val signaling = KtorSignalingService(container = container, parentScope = sessionScope)
    val sessionManager =
        DefaultRemoteSessionManager(
            signaling = signaling,
            webrtc = webrtcEngine,
            hostAdapter = hostIntegration.adapter,
            localDeviceIdProvider = container::currentDeviceId,
            scope = sessionScope,
            clipboardEnabled = clipboardSupported,
            clipboardAutoSync = { clientPreferences.autoClipboard },
            proxyActive = { container.proxyManager.effectiveProxy().isNonDirect },
        )
    // Optional remote password recall may be unavailable, but a failed host write must be visible and retryable.
    val vault = lazy { if (persistPasswords) platformConnectionPasswordVault() else null }
    val hostAccess = HostAccessPreferences({ vault.value }, sessionScope)
    val persistedHost = hostAccess.wrap(sessionManager, sessionManager::restoreHostAccessPolicy)
    val hostController = hostConfiguration?.wrap(persistedHost) ?: persistedHost
    val app =
        koinApplication {
            modules(
                module {
                    single<AuthRepository> { container.authRepository }
                    single<DeviceRepository> { container.deviceRepository }
                    single<SignalingService> { signaling }
                    single<RemoteControlController> { sessionManager }
                    single<HostAgentController> { hostController }
                    factory { ObserveSessionUseCase(get()) }
                    factory { RegisterAccountUseCase(get()) }
                    factory { RequestSliderCaptchaUseCase(get()) }
                    factory { VerifySliderCaptchaUseCase(get()) }
                    factory { VerifyEmailUseCase(get()) }
                    factory { LoginUseCase(get()) }
                    factory { LogoutUseCase(get()) }
                    factory { UpdateServerUrlUseCase(get()) }
                    factory { ObserveDevicesUseCase(get()) }
                    factory { EnsureCurrentDeviceUseCase(get()) }
                    factory { RefreshDevicesUseCase(get()) }
                    factory { HeartbeatDeviceUseCase(get()) }
                    factory { RevokeDeviceUseCase(get()) }
                    factory { RotateConnectCodeUseCase(get()) }
                    factory { SetAllowCodeConnectUseCase(get()) }
                    factory { ObserveRemoteSessionUseCase(get()) }
                    factory { ConnectToDeviceUseCase(get()) }
                    factory { SendRemoteInputUseCase(get()) }
                    factory { RetryRemoteSessionUseCase(get()) }
                    factory { DisconnectRemoteSessionUseCase(get()) }
                    factory { ObserveHostStatusUseCase(get()) }
                    factory { ConfigureHostAgentUseCase(get()) }
                },
            )
        }
    return AnkiAppGraph(
        container,
        app,
        webrtcEngine,
        sessionManager,
        sessionScope,
        hostIntegration,
        clientPreferences = clientPreferences,
        hostConfiguration = hostConfiguration,
        hostAccessPreferences = hostAccess,
        passwordVault = vault,
    )
}

@Composable
fun rememberDefaultAnkiAppGraph(): AnkiAppGraph {
    val graph =
        remember {
            val db = createPlatformDatabase()
            val container =
                AnkiDataContainer(
                    database = db,
                    sessionStore = createPlatformSessionStore(),
                    proxyStore = createPlatformProxyStore(),
                )
            createAnkiAppGraph(container)
        }
    DisposableEffect(graph) {
        onDispose { graph.close() }
    }
    return graph
}

private fun SessionState.SignedIn?.sameAuthorization(other: SessionState.SignedIn?): Boolean =
    this != null && other != null && authorizationIdentity() == other.authorizationIdentity()

private fun SessionState.SignedIn.authorizationIdentity() = Triple(serverUrl, user.id, authenticationEpoch)
