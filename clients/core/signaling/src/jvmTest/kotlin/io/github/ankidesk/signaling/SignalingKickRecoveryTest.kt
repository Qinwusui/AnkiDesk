package io.github.ankidesk.signaling

import io.ktor.client.HttpClient
import io.ktor.client.engine.cio.CIO
import io.ktor.client.plugins.websocket.WebSockets
import io.ktor.server.application.install
import io.ktor.server.engine.embeddedServer
import io.ktor.server.routing.routing
import io.ktor.server.websocket.webSocket
import io.ktor.websocket.Frame
import io.ktor.websocket.readBytes
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import kotlinx.coroutines.withTimeout
import kotlinx.coroutines.withTimeoutOrNull
import okio.ByteString.Companion.toByteString
import io.github.ankidesk.crypto.Ed25519
import io.github.ankidesk.domain.session.IceServerConfig
import io.github.ankidesk.domain.session.PeerCapabilities
import io.github.ankidesk.domain.session.RemoteInputCommand
import io.github.ankidesk.domain.session.RemoteSessionPhase
import io.github.ankidesk.domain.session.SignalingEvent
import io.github.ankidesk.host.core.HostPlatformAdapter
import io.github.ankidesk.proto.signal.v1.Challenge
import io.github.ankidesk.proto.signal.v1.ClientMessage
import io.github.ankidesk.proto.signal.v1.HelloAck
import io.github.ankidesk.proto.signal.v1.KickReason
import io.github.ankidesk.proto.signal.v1.Kicked
import io.github.ankidesk.proto.signal.v1.ServerMessage
import io.github.ankidesk.session.DefaultRemoteSessionManager
import io.github.ankidesk.webrtc.AnkiPeerConnection
import io.github.ankidesk.webrtc.WebRtcEngine
import java.net.ServerSocket
import java.util.concurrent.CopyOnWriteArrayList
import java.util.concurrent.atomic.AtomicInteger
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFalse
import kotlin.test.assertNotNull

class SignalingKickRecoveryTest {
    @Test
    fun revokedDeviceKickStopsControllerAndCannotRetryItsCredentials() = verifyTerminalKick(KickReason.KICK_REASON_DEVICE_REVOKED)

    @Test
    fun replacedDeviceKickDoesNotReconnectAndFightItsReplacement() = verifyTerminalKick(KickReason.KICK_REASON_REPLACED)

    @Test
    fun tokenExpiryRefreshesAuthenticationWithoutTerminallyBlockingTheDevice() =
        runBlocking {
            val harness = KickHarness(KickReason.KICK_REASON_TOKEN_EXPIRED)
            try {
                harness.service.start()
                withTimeout(3_000) { harness.service.connected.first { it } }
                harness.service.sendConnectRequest("expire-token", "host")
                withTimeout(3_000) {
                    while (harness.connections.get() < 2 || !harness.service.connected.value) delay(10)
                }
                assertEquals(listOf("initial", "jwt"), harness.failedTokens.toList())
                assertEquals(null, harness.service.terminalKick.value)
            } finally {
                harness.close()
            }
        }

    private fun verifyTerminalKick(reason: KickReason) =
        runBlocking {
            val harness = KickHarness(reason)
            try {
                harness.service.start()
                withTimeout(3_000) { harness.service.connected.first { it } }
                harness.controller.setAccessPassword("local-host-password")
                harness.controller.setHostingEnabled(true)
                // A host cannot initiate a second connection. Switch roles before exercising the kick path.
                harness.controller.connect("remote-host", "Windows", "remote-password", false)
                assertEquals(RemoteSessionPhase.Idle, harness.controller.sessionState.value.phase)
                assertEquals(0, harness.requests.get())
                assertEquals(true, harness.controller.hostStatus.value.hostingEnabled)
                harness.controller.setHostingEnabled(false)
                harness.controller.connect("remote-host", "Windows", "remote-password", false)
                val failed = withTimeoutOrNull(2_000) { harness.controller.sessionState.first { it.phase == RemoteSessionPhase.Failed } }
                assertNotNull(failed, "Wire Kicked must immediately terminate the controller, not wait for handshake timeout")
                assertFalse(failed.retryAvailable)
                withTimeout(2_000) { harness.service.connected.first { !it } }
                val kicked = harness.service.events.first { it is SignalingEvent.Kicked } as SignalingEvent.Kicked
                assertNotNull(kicked.reason)
                harness.service.start()
                harness.controller.retry()
                harness.controller.connect("remote-host", "Windows", "remote-password", false)
                delay(1_700)
                assertEquals(1, harness.connections.get(), "Terminal kick must stop the WebSocket reconnect loop")
                assertEquals(1, harness.requests.get(), "Revoked/replaced credentials must not create another request")
                assertFalse(harness.controller.hostStatus.value.hostingEnabled)
                assertFalse(harness.controller.hostStatus.value.hasAccessPassword)
                harness.service.onAccountAuthenticated()
                harness.service.start()
                withTimeout(3_000) { harness.service.connected.first { it } }
                assertEquals(2, harness.connections.get(), "Explicit authentication must allow a fresh connection")
            } finally {
                harness.close()
            }
        }
}

internal class KickHarness(
    reason: KickReason,
    onTerminalKick: suspend (Long, () -> Boolean) -> Unit = { _, _ -> },
    authenticationEpoch: () -> Long = { 0L },
) {
    private val port = ServerSocket(0).use { it.localPort }
    val connections = AtomicInteger()
    val requests = AtomicInteger()
    val failedTokens = CopyOnWriteArrayList<String>()
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Default)
    private val http = HttpClient(CIO) { install(WebSockets) }
    private val keyPair = Ed25519.generateKeyPair()
    private val server =
        embeddedServer(io.ktor.server.cio.CIO, port = port, host = "127.0.0.1") {
            install(io.ktor.server.websocket.WebSockets)
            routing {
                webSocket("/v1/signal") {
                    connections.incrementAndGet()
                    send(
                        Frame.Binary(
                            true,
                            ServerMessage.ADAPTER.encode(ServerMessage(challenge = Challenge(ByteArray(32).toByteString()))),
                        ),
                    )
                    incoming.receive()
                    send(
                        Frame.Binary(true, ServerMessage.ADAPTER.encode(ServerMessage(hello_ack = HelloAck(ping_interval_seconds = 15)))),
                    )
                    for (frame in incoming) {
                        if (frame !is Frame.Binary) continue
                        val message = ClientMessage.ADAPTER.decode(frame.readBytes())
                        if (message.connect_request != null) {
                            requests.incrementAndGet()
                            send(Frame.Binary(true, ServerMessage.ADAPTER.encode(ServerMessage(kicked = Kicked(reason)))))
                        }
                    }
                }
            }
        }.start(wait = false)
    val service =
        KtorSignalingService(http, { failed ->
            failedTokens += failed ?: "initial"
            "http://127.0.0.1:$port" to "jwt"
        }, {
            "controller-device" to
                keyPair
        }, { _, _ -> }, {}, scope, onTerminalKick, authenticationEpoch)
    val controller =
        DefaultRemoteSessionManager(service, UnusedWebRtcEngine, ReadyHostAdapter, { "controller-device" }, scope)

    fun close() {
        service.stop()
        scope.cancel()
        http.close()
        server.stop(100, 300)
    }
}

private object UnusedWebRtcEngine : WebRtcEngine {
    override fun createPeerConnection(iceServers: List<IceServerConfig>, forceRelay: Boolean): AnkiPeerConnection =
        error("Kicked before session readiness; no WebRTC peer should be created")
}

private object ReadyHostAdapter : HostPlatformAdapter {
    override fun capabilities(): PeerCapabilities = PeerCapabilities()

    override fun isScreenCaptureReady(): Boolean = true

    override fun isInputReady(): Boolean = true

    override fun prepareHost(): Boolean = true

    override fun stopHost() = Unit

    override fun injectInput(command: RemoteInputCommand) = Unit
}
