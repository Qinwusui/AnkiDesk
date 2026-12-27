package io.github.ankidesk.signaling

import io.ktor.client.HttpClient
import io.ktor.client.engine.cio.CIO
import io.ktor.client.plugins.websocket.WebSockets
import io.ktor.server.application.install
import io.ktor.server.engine.EmbeddedServer
import io.ktor.server.engine.embeddedServer
import io.ktor.server.routing.routing
import io.ktor.server.websocket.webSocket
import io.ktor.websocket.Frame
import io.ktor.websocket.readBytes
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.runBlocking
import okio.ByteString.Companion.toByteString
import io.github.ankidesk.crypto.Ed25519
import io.github.ankidesk.crypto.Ed25519KeyPair
import io.github.ankidesk.domain.session.SignalingEvent
import io.github.ankidesk.domain.session.SignalingSdpType
import io.github.ankidesk.proto.signal.v1.Challenge
import io.github.ankidesk.proto.signal.v1.ClientMessage
import io.github.ankidesk.proto.signal.v1.HelloAck
import io.github.ankidesk.proto.signal.v1.IceServer
import io.github.ankidesk.proto.signal.v1.PresenceUpdate
import io.github.ankidesk.proto.signal.v1.ServerMessage
import io.github.ankidesk.proto.signal.v1.SessionReady
import java.net.ServerSocket
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertTrue

class KtorSignalingServiceTest {
    @Test
    fun authenticatesWithEd25519ReceivesPresenceAndRelaysSession() =
        runBlocking {
            val port = ServerSocket(0).use { it.localPort }
            val keyPair = Ed25519.generateKeyPair()
            val verifiedSig = CompletableDeferred<Boolean>()
            val gotConnect = CompletableDeferred<String>()
            val gotSdp = CompletableDeferred<String>()
            val server = startTestSignalServer(port, keyPair, verifiedSig, gotConnect, gotSdp)
            val http = HttpClient(CIO) { install(WebSockets) }
            val presenceLog = mutableListOf<Pair<String, Boolean>>()
            val svc =
                KtorSignalingService(
                    httpClient = http,
                    accessProvider = { "http://127.0.0.1:$port" to "jwt-token" },
                    deviceIdentityProvider = { "dev-ctrl" to keyPair },
                    onPresenceChanged = { id, on -> presenceLog += (id to on) },
                    onDeviceListRefresh = {},
                )

            try {
                svc.start()
                svc.connected.first { it }
                assertTrue(verifiedSig.await())

                svc.sendConnectRequest("sess-1", "peer-1")
                assertEquals("sess-1", gotConnect.await())
                val ev = svc.events.first { it is SignalingEvent.SessionReady } as SignalingEvent.SessionReady
                assertEquals(
                    "turn:127.0.0.1:5349",
                    ev.iceServers
                        .single()
                        .urls
                        .single(),
                )

                svc.sendSdp("sess-1", SignalingSdpType.Offer, "v=0\r\n")
                assertEquals("v=0\r\n", gotSdp.await())
                assertTrue(("peer-1" to true) in presenceLog)
            } finally {
                svc.stop()
                http.close()
                server.stop(100, 300)
            }
        }

    @Test
    fun requestsConnectionByCodeAndDecodesPeerMetadata() =
        runBlocking {
            val port = ServerSocket(0).use { it.localPort }
            val keyPair = Ed25519.generateKeyPair()
            val gotCode = CompletableDeferred<String>()
            val challengeNonce = ByteArray(32) { (it + 3).toByte() }
            val server =
                embeddedServer(io.ktor.server.cio.CIO, port = port, host = "127.0.0.1") {
                    install(io.ktor.server.websocket.WebSockets)
                    routing {
                        webSocket("/v1/signal") {
                            send(
                                Frame.Binary(
                                    true,
                                    ServerMessage.ADAPTER.encode(ServerMessage(challenge = Challenge(challengeNonce.toByteString()))),
                                ),
                            )
                            ClientMessage.ADAPTER.decode((incoming.receive() as Frame.Binary).readBytes())
                            send(Frame.Binary(true, ServerMessage.ADAPTER.encode(ServerMessage(hello_ack = HelloAck(ping_interval_seconds = 15)))))
                            for (frame in incoming) {
                                val msg = ClientMessage.ADAPTER.decode((frame as Frame.Binary).readBytes())
                                msg.connect_request?.let { req ->
                                    gotCode.complete(req.target_connect_code)
                                    val ready =
                                        SessionReady(
                                            session_id = req.session_id,
                                            ice_servers = listOf(IceServer(urls = listOf("turn:127.0.0.1:5349"))),
                                            peer_device_id = "peer-mac-1",
                                            peer_device_name = "MacBook Pro",
                                            peer_platform = "macos",
                                        )
                                    send(Frame.Binary(true, ServerMessage.ADAPTER.encode(ServerMessage(session_ready = ready))))
                                }
                            }
                        }
                    }
                }.start(wait = false)
            val http = HttpClient(CIO) { install(WebSockets) }
            val svc =
                KtorSignalingService(
                    httpClient = http,
                    accessProvider = { "http://127.0.0.1:$port" to "jwt-token" },
                    deviceIdentityProvider = { "dev-android" to keyPair },
                    onPresenceChanged = { _, _ -> },
                    onDeviceListRefresh = {},
                )
            try {
                svc.start()
                svc.connected.first { it }
                svc.requestConnectionByCode("sess-code", "123456789")
                assertEquals("123456789", gotCode.await())
                val ev = svc.events.first { it is SignalingEvent.SessionReady } as SignalingEvent.SessionReady
                assertEquals("sess-code", ev.sessionId)
                assertEquals("peer-mac-1", ev.peerDeviceId)
                assertEquals("MacBook Pro", ev.peerDeviceName)
                assertEquals("macos", ev.peerPlatform)
            } finally {
                svc.stop()
                http.close()
                server.stop(100, 300)
            }
        }
}

private fun startTestSignalServer(
    port: Int,
    keyPair: Ed25519KeyPair,
    verifiedSig: CompletableDeferred<Boolean>,
    gotConnect: CompletableDeferred<String>,
    gotSdp: CompletableDeferred<String>,
): EmbeddedServer<*, *> {
    val challengeNonce = ByteArray(32) { (it + 1).toByte() }
    return embeddedServer(io.ktor.server.cio.CIO, port = port, host = "127.0.0.1") {
        install(io.ktor.server.websocket.WebSockets)
        routing {
            webSocket("/v1/signal") {
                send(Frame.Binary(true, ServerMessage.ADAPTER.encode(ServerMessage(challenge = Challenge(challengeNonce.toByteString())))))
                val first = ClientMessage.ADAPTER.decode((incoming.receive() as Frame.Binary).readBytes())
                verifiedSig.complete(
                    Ed25519.verify(keyPair.publicKey, challengeNonce, first.hello!!.nonce_signature.toByteArray()),
                )
                send(Frame.Binary(true, ServerMessage.ADAPTER.encode(ServerMessage(hello_ack = HelloAck(ping_interval_seconds = 15)))))
                send(
                    Frame.Binary(
                        true,
                        ServerMessage.ADAPTER.encode(ServerMessage(presence_update = PresenceUpdate("peer-1", online = true))),
                    ),
                )
                for (frame in incoming) {
                    val msg = ClientMessage.ADAPTER.decode((frame as Frame.Binary).readBytes())
                    msg.connect_request?.let { req ->
                        gotConnect.complete(req.session_id)
                        val ready = SessionReady(req.session_id, listOf(IceServer(urls = listOf("turn:127.0.0.1:5349"))))
                        send(Frame.Binary(true, ServerMessage.ADAPTER.encode(ServerMessage(session_ready = ready))))
                    }
                    msg.sdp?.let { gotSdp.complete(it.sdp) }
                }
            }
        }
    }.start(wait = false)
}
