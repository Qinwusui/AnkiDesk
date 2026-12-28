package io.github.ankidesk.signaling

import io.ktor.client.HttpClient
import io.ktor.client.plugins.websocket.webSocketSession
import io.ktor.websocket.CloseReason
import io.ktor.websocket.WebSocketSession
import io.ktor.websocket.close
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asSharedFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import okio.ByteString.Companion.toByteString
import io.github.ankidesk.crypto.Ed25519
import io.github.ankidesk.crypto.Ed25519KeyPair
import io.github.ankidesk.data.AnkiDataContainer
import io.github.ankidesk.data.classifyProxyException
import io.github.ankidesk.domain.session.EffectiveProxy
import io.github.ankidesk.domain.session.RelayAction
import io.github.ankidesk.domain.session.SignalingEvent
import io.github.ankidesk.domain.session.SignalingKickReason
import io.github.ankidesk.domain.session.SignalingRejectReason
import io.github.ankidesk.domain.session.SignalingSdpType
import io.github.ankidesk.domain.session.SignalingService
import io.github.ankidesk.proto.signal.v1.AuthFailureReport
import io.github.ankidesk.proto.signal.v1.ClientMessage
import io.github.ankidesk.proto.signal.v1.ConnectRequest
import io.github.ankidesk.proto.signal.v1.ConnectResponse
import io.github.ankidesk.proto.signal.v1.ErrorCode
import io.github.ankidesk.proto.signal.v1.Hello
import io.github.ankidesk.proto.signal.v1.HelloAck
import io.github.ankidesk.proto.signal.v1.IceCandidate
import io.github.ankidesk.proto.signal.v1.Ping
import io.github.ankidesk.proto.signal.v1.RelayRequest
import io.github.ankidesk.proto.signal.v1.ServerMessage
import io.github.ankidesk.proto.signal.v1.SessionDescription
import io.github.ankidesk.proto.signal.v1.SessionEnd
import io.github.ankidesk.proto.signal.v1.TransferRequest

private const val RECONNECT_DELAY_MS = 1_500L
private const val WAIT_DEVICE_DELAY_MS = 300L
private const val MILLIS_PER_SECOND = 1_000L
private const val DEFAULT_PING_SEC = 15L
private const val SIGNAL_REPLAY_CAP = 16
private const val SIGNAL_BUFFER_CAP = 64

@Suppress("TooManyFunctions") // SignalingService methods translate named protocol operations.
class KtorSignalingService(
    private val httpClientProvider: () -> HttpClient,
    private val accessProvider: suspend (failedToken: String?) -> Pair<String, String>,
    private val deviceIdentityProvider: suspend () -> Pair<String?, Ed25519KeyPair>,
    private val onPresenceChanged: suspend (deviceId: String, online: Boolean) -> Unit,
    private val onDeviceListRefresh: suspend () -> Unit,
    private val parentScope: CoroutineScope = CoroutineScope(SupervisorJob() + Dispatchers.Default),
    private val onTerminalKick: suspend (Long, () -> Boolean) -> Unit = { _, _ -> },
    private val authenticationEpoch: () -> Long = { 0L },
    private val reconfigureEvents: Flow<Unit>? = null,
    private val effectiveProxy: () -> EffectiveProxy = { EffectiveProxy() },
    private val onProxyFailure: (String) -> Unit = {},
) : SignalingService {
    constructor(
        httpClient: HttpClient,
        accessProvider: suspend (failedToken: String?) -> Pair<String, String>,
        deviceIdentityProvider: suspend () -> Pair<String?, Ed25519KeyPair>,
        onPresenceChanged: suspend (deviceId: String, online: Boolean) -> Unit,
        onDeviceListRefresh: suspend () -> Unit,
        parentScope: CoroutineScope = CoroutineScope(SupervisorJob() + Dispatchers.Default),
        onTerminalKick: suspend (Long, () -> Boolean) -> Unit = { _, _ -> },
        authenticationEpoch: () -> Long = { 0L },
    ) : this(
        httpClientProvider = { httpClient },
        accessProvider = accessProvider,
        deviceIdentityProvider = deviceIdentityProvider,
        onPresenceChanged = onPresenceChanged,
        onDeviceListRefresh = onDeviceListRefresh,
        parentScope = parentScope,
        onTerminalKick = onTerminalKick,
        authenticationEpoch = authenticationEpoch,
    )

    constructor(
        container: AnkiDataContainer,
        parentScope: CoroutineScope = CoroutineScope(SupervisorJob() + Dispatchers.Default),
    ) : this(
        httpClientProvider = { container.httpClient },
        accessProvider = { failed ->
            if (failed == null) {
                container.currentAccessOrRefresh()
            } else {
                container.currentAccessOrRefresh().first to container.refreshAccessToken(failed)
            }
        },
        deviceIdentityProvider = { container.currentDeviceId() to container.currentDeviceKeyPair() },
        onPresenceChanged = { deviceId, online -> container.deviceCache.updateOnline(deviceId, online) },
        onDeviceListRefresh = { container.deviceRepository.refreshDevices() },
        parentScope = parentScope,
        onTerminalKick = { epoch, isCurrent -> container.invalidateLocalSession(epoch, isCurrent) },
        authenticationEpoch = { container.currentAuthenticationEpoch },
        reconfigureEvents = container.proxyManager.reconfigureEvents,
        effectiveProxy = container.proxyManager::effectiveProxy,
        onProxyFailure = container.proxyManager::reportRuntimeFailure,
    )

    private val connectedState = MutableStateFlow(false)
    private val authority = SignalingAuthority(authenticationEpoch)
    private val eventsFlow = MutableSharedFlow<SignalingEvent>(replay = SIGNAL_REPLAY_CAP, extraBufferCapacity = SIGNAL_BUFFER_CAP)
    private val sendMutex = Mutex()
    private val lifecycleMutex = Mutex()
    private var loopJob: Job? = null
    private var reconfigureJob: Job? = null
    private var activeSession: WebSocketSession? = null
    private var activeOwner: ConnectionOwner? = null
    private var activeSecure = false
    private var pingNonce = 1L
    @kotlin.concurrent.Volatile
    private var forceImmediateReconnect = false

    override val connected: StateFlow<Boolean> = connectedState.asStateFlow()
    override val events: Flow<SignalingEvent> = eventsFlow.asSharedFlow()
    override val terminalKick: StateFlow<SignalingKickReason?> = authority.terminalKick

    override fun onAccountAuthenticated() {
        authority.authenticated()
    }

    override fun start() {
        if (terminalKick.value != null || loopJob?.isActive == true) return
        loopJob = parentScope.launch { runConnectLoop() }
        if (reconfigureEvents != null && reconfigureJob?.isActive != true) {
            reconfigureJob =
                parentScope.launch {
                    reconfigureEvents.collect {
                        forceImmediateReconnect = true
                        val session = activeSession
                        if (session != null) {
                            runCatchingNonCancel { session.close(CloseReason(CloseReason.Codes.NORMAL, "proxy-changed")) }
                        }
                    }
                }
        }
    }

    override fun stop() {
        authority.stop()
        reconfigureJob?.cancel()
        reconfigureJob = null
        loopJob?.cancel()
        loopJob = null
        connectedState.value = false
        val session = activeSession
        activeSession = null
        activeOwner = null
        activeSecure = false
        if (session != null) {
            parentScope.launch { runCatchingNonCancel { session.close(CloseReason(CloseReason.Codes.NORMAL, "stop")) } }
        }
    }

    override suspend fun sendConnectRequest(sessionId: String, targetDeviceId: String) {
        sendClientMessage(ClientMessage(connect_request = ConnectRequest(session_id = sessionId, target_device_id = targetDeviceId)))
    }

    override suspend fun requestFileTransfer(sessionId: String, targetDeviceId: String, route: Int) {
        sendClientMessage { secure ->
            check(secure) { "File transfer requires WSS" }
            ClientMessage(transfer_request = TransferRequest(session_id = sessionId, target_device_id = targetDeviceId, route = route))
        }
    }

    override suspend fun requestFileTransferByCode(sessionId: String, connectCode: String, route: Int) {
        sendClientMessage { secure ->
            check(secure) { "File transfer requires WSS" }
            ClientMessage(transfer_request = TransferRequest(session_id = sessionId, target_connect_code = connectCode, route = route))
        }
    }

    override suspend fun requestConnectionWithAccountAuth(sessionId: String, targetDeviceId: String) =
        requestConnectionWithAccountAuth(sessionId, targetDeviceId, preferRelay = false)

    override suspend fun requestConnectionWithAccountAuth(sessionId: String, targetDeviceId: String, preferRelay: Boolean) {
        sendClientMessage { secure ->
            ClientMessage(
                connect_request = ConnectRequest(session_id = sessionId, target_device_id = targetDeviceId, supports_account_auth = secure, prefer_relay = preferRelay),
            )
        }
    }

    override suspend fun requestConnectionByCode(sessionId: String, connectCode: String) =
        requestConnectionByCode(sessionId, connectCode, preferRelay = false)

    override suspend fun requestConnectionByCode(sessionId: String, connectCode: String, preferRelay: Boolean) {
        sendClientMessage { secure ->
            ClientMessage(
                connect_request = ConnectRequest(session_id = sessionId, target_connect_code = connectCode, supports_account_auth = secure, prefer_relay = preferRelay),
            )
        }
    }

    override suspend fun sendRelayRequest(sessionId: String, sequence: Long, action: RelayAction, grantId: String) {
        sendClientMessage { secure ->
            check(secure) { "Relay authorization requires WSS" }
            ClientMessage(relay_request = RelayRequest(
                session_id = sessionId,
                sequence = sequence,
                action = when (action) {
                    RelayAction.Renew -> io.github.ankidesk.proto.signal.v1.RelayAction.RELAY_ACTION_RENEW
                    RelayAction.Release -> io.github.ankidesk.proto.signal.v1.RelayAction.RELAY_ACTION_RELEASE
                },
                grant_id = grantId,
            ))
        }
    }

    override suspend fun acceptConnectionWithAccountAuth(sessionId: String) {
        sendClientMessage { secure ->
            ClientMessage(connect_response = ConnectResponse(session_id = sessionId, accepted = true, allow_account_auth = secure))
        }
    }

    override suspend fun sendConnectResponse(sessionId: String, accepted: Boolean, rejectReason: SignalingRejectReason) {
        sendClientMessage(
            ClientMessage(
                connect_response = ConnectResponse(session_id = sessionId, accepted = accepted, reject_reason = rejectReason.toProto()),
            ),
        )
    }

    override suspend fun sendSdp(sessionId: String, type: SignalingSdpType, sdp: String) {
        sendClientMessage(ClientMessage(sdp = SessionDescription(session_id = sessionId, type = type.toProto(), sdp = sdp)))
    }

    override suspend fun sendIce(sessionId: String, candidate: String, sdpMid: String, sdpMLineIndex: Int) {
        sendClientMessage(
            ClientMessage(
                ice = IceCandidate(session_id = sessionId, candidate = candidate, sdp_mid = sdpMid, sdp_m_line_index = sdpMLineIndex),
            ),
        )
    }

    override suspend fun sendSessionEnd(sessionId: String) {
        sendClientMessage(ClientMessage(session_end = SessionEnd(session_id = sessionId)))
    }

    override suspend fun reportAuthFailure(sessionId: String, consecutiveFailures: Int) {
        sendClientMessage(
            ClientMessage(auth_failure_report = AuthFailureReport(session_id = sessionId, consecutive_failures = consecutiveFailures)),
        )
    }

    private suspend fun runConnectLoop() {
        var failedToken: String? = null
        val owner = authority.capture()
        while (parentScope.isActive && authority.isCurrent(owner)) {
            val (deviceId, keyPair) = deviceIdentityProvider()
            if (deviceId.isNullOrBlank()) {
                connectedState.value = false
                delay(WAIT_DEVICE_DELAY_MS)
                continue
            }
            val usedProxy = effectiveProxy()
            failedToken =
                try {
                    runSingleConnection(
                        ctx =
                            SignalingConnectionCtx(
                                httpClient = httpClientProvider(),
                                relayRequired = usedProxy.isNonDirect,
                                accessProvider = accessProvider,
                                onPresenceChanged = onPresenceChanged,
                                onDeviceListRefresh = onDeviceListRefresh,
                                parentScope = parentScope,
                                connectedState = connectedState,
                                eventsFlow = eventsFlow,
                                sendMutex = sendMutex,
                                lifecycleMutex = lifecycleMutex,
                                getActiveSession = { activeSession },
                                setActiveSession = { session, secure ->
                                    activeSession = session
                                    activeOwner = if (session == null) null else owner
                                    activeSecure = secure
                                },
                                nextPingNonce = { ++pingNonce },
                                isCurrent = { authority.isCurrent(owner) },
                                onKicked = { reason ->
                                    if (reason != SignalingKickReason.TokenExpired && authority.kick(owner, reason)) {
                                        onTerminalKick(owner.authentication) { authority.isCurrent(owner) }
                                    }
                                },
                            ),
                        failedToken = failedToken,
                        deviceId = deviceId,
                        keyPair = keyPair,
                    )
                } catch (e: CancellationException) {
                    throw e
                } catch (e: Exception) {
                    val reason = classifyProxyException(e, usedProxy)
                    if (reason != null) {
                        onProxyFailure(reason)
                        forceImmediateReconnect = true
                    }
                    failedToken
                }
            if (!authority.isCurrent(owner)) return
            connectedState.value = false
            if (terminalKick.value != null) return
            if (forceImmediateReconnect) {
                forceImmediateReconnect = false
            } else {
                delay(RECONNECT_DELAY_MS)
            }
        }
    }

    private suspend fun sendClientMessage(msg: ClientMessage) = sendClientMessage { msg }

    private suspend fun sendClientMessage(build: (Boolean) -> ClientMessage) {
        val (ws, secure) =
            lifecycleMutex.withLock {
                val socket = activeSession?.takeIf { activeOwner?.let(authority::isCurrent) == true } ?: error("Signaling not connected")
                socket to activeSecure
            }
        writeBinaryMessage(ws, sendMutex, build(secure))
    }
}

private class SignalingConnectionCtx(
    val httpClient: HttpClient,
    val accessProvider: suspend (failedToken: String?) -> Pair<String, String>,
    val onPresenceChanged: suspend (deviceId: String, online: Boolean) -> Unit,
    val onDeviceListRefresh: suspend () -> Unit,
    val parentScope: CoroutineScope,
    val relayRequired: Boolean,
    val connectedState: MutableStateFlow<Boolean>,
    val eventsFlow: MutableSharedFlow<SignalingEvent>,
    val sendMutex: Mutex,
    val lifecycleMutex: Mutex,
    val getActiveSession: () -> WebSocketSession?,
    val setActiveSession: (WebSocketSession?, Boolean) -> Unit,
    val nextPingNonce: () -> Long,
    val onKicked: suspend (SignalingKickReason) -> Unit,
    val isCurrent: () -> Boolean,
)

@Suppress("TooGenericExceptionCaught")
private suspend fun runSingleConnection(
    ctx: SignalingConnectionCtx,
    failedToken: String?,
    deviceId: String,
    keyPair: Ed25519KeyPair,
): String? {
    var nextFailedToken: String? = null
    var ws: WebSocketSession? = null
    var pingJob: Job? = null
    try {
        val (serverUrl, accessToken) = ctx.accessProvider(failedToken)
        if (!ctx.isCurrent()) return null
        val connection = ctx.httpClient.webSocketSession(toWebSocketUrl(serverUrl))
        val secure = connection.call.request.url.protocol.name in setOf("https", "wss")
        ws = connection
        ctx.lifecycleMutex.withLock { if (ctx.isCurrent()) ctx.setActiveSession(connection, secure) }
        val helloAck = performHandshake(ws, ctx.sendMutex, accessToken, deviceId, keyPair, secure, ctx.relayRequired)
        if (helloAck == null) {
            nextFailedToken = accessToken
        } else if (ctx.isCurrent()) {
            ctx.connectedState.value = true
            val pingSec = helloAck.ping_interval_seconds.toLong().takeIf { it > 0L } ?: DEFAULT_PING_SEC
            pingJob = ctx.parentScope.launch { runPingLoop(ctx, ws, pingSec) }
            val kicked = readIncomingFrames(ws, ctx, secure)
            if (kicked == SignalingKickReason.TokenExpired) nextFailedToken = accessToken
        }
    } catch (e: CancellationException) {
        throw e
    } catch (_: Exception) {
    } finally {
        pingJob?.cancel()
        ctx.lifecycleMutex.withLock { if (ctx.getActiveSession() === ws) ctx.setActiveSession(null, false) }
        if (ws != null) runCatchingNonCancel { ws.close() }
    }
    return nextFailedToken
}

private suspend fun runPingLoop(ctx: SignalingConnectionCtx, ws: WebSocketSession, intervalSec: Long) {
    while (ctx.parentScope.isActive && ctx.isCurrent() && ctx.getActiveSession() === ws) {
        delay(intervalSec * MILLIS_PER_SECOND)
        if (!ctx.isCurrent()) return
        writeBinaryMessage(ws, ctx.sendMutex, ClientMessage(ping = Ping(nonce = ctx.nextPingNonce())))
    }
}

private suspend fun readIncomingFrames(ws: WebSocketSession, ctx: SignalingConnectionCtx, secure: Boolean): SignalingKickReason? {
    var keepOpen = true
    while (keepOpen && ctx.isCurrent()) {
        val msg = readNextBinaryServerMessage(ws)?.takeIf { ctx.isCurrent() } ?: break
        keepOpen = dispatchServerMessage(msg, ctx.onPresenceChanged, ctx.onDeviceListRefresh, ctx.eventsFlow, secure)
        msg.kicked?.let { kicked ->
            val reason = kicked.reason.toDomain()
            ctx.onKicked(reason)
            return reason
        }
    }
    return null
}

private suspend fun performHandshake(
    ws: WebSocketSession,
    sendMutex: Mutex,
    accessToken: String,
    deviceId: String,
    keyPair: Ed25519KeyPair,
    secure: Boolean,
    relayRequired: Boolean,
): HelloAck? {
    val challenge = readNextBinaryServerMessage(ws)?.challenge
    if (challenge != null) {
        val sig = Ed25519.sign(keyPair.seed, challenge.nonce.toByteArray())
        writeBinaryMessage(
            ws,
            sendMutex,
            ClientMessage(
                hello = Hello(access_token = accessToken, device_id = deviceId, nonce_signature = sig.toByteString(),
                    supports_relay_budget = secure, relay_required = relayRequired),
            ),
        )
    }
    val reply = if (challenge != null) readNextBinaryServerMessage(ws) else null
    val rejected = reply?.error?.code == ErrorCode.ERROR_CODE_UNAUTHENTICATED
    return if (rejected) null else reply?.hello_ack
}

@Suppress("TooGenericExceptionCaught")
private suspend inline fun runCatchingNonCancel(block: () -> Unit) {
    try {
        block()
    } catch (e: CancellationException) {
        throw e
    } catch (_: Exception) {
    }
}
