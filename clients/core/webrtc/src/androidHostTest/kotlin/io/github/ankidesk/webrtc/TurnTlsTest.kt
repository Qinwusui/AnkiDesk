package io.github.ankidesk.webrtc

import kotlinx.coroutines.flow.emptyFlow
import kotlinx.coroutines.test.runTest
import io.github.ankidesk.domain.session.EffectiveProxy
import io.github.ankidesk.domain.session.ProxyFailureException
import io.github.ankidesk.domain.session.ProxyMode
import io.github.ankidesk.domain.session.SignalingSdpType
import io.github.ankidesk.domain.session.IceServerConfig
import java.io.DataInputStream
import java.net.BindException
import java.net.InetAddress
import java.net.ServerSocket
import java.net.Socket
import java.net.SocketTimeoutException
import kotlin.test.Test
import kotlin.test.assertFalse
import kotlin.test.assertEquals
import kotlin.test.assertFailsWith
import kotlin.test.assertNull
import kotlin.test.assertTrue
import kotlin.time.Duration.Companion.seconds
import kotlin.time.TimeSource

class TurnTlsTest {
    private val localhost = InetAddress.getByName("127.0.0.1")
    private val origin = "turns:relay.example.org:8443?transport=tcp"

    @Test
    fun onlyAcceptsTlsTurnOrigins() {
        assertEquals("relay.example.org" to 8443, turnTlsOrigin(origin))
        for (url in listOf(
            "turn:relay.example.org:8443?transport=tcp",
            "turns:relay.example.org:8443?transport=udp",
            "turns:relay.example.org:0?transport=tcp",
            "turns:relay.example.org:65536?transport=tcp",
            "turns:user@relay.example.org:8443?transport=tcp",
            "$origin&other=1",
        )) {
            assertNull(turnTlsOrigin(url))
        }
    }

    @Test
    fun directAndMixedIceAreUntouchedAndFailedCreationDoesNotLeakAListener() {
        val tls = IceServerConfig(listOf(origin), "fixture", "test")
        val mixed = tls.copy(urls = tls.urls + "turn:localhost:3478?transport=udp")
        for ((config, force) in listOf(tls to false, mixed to true)) {
            assertFailsWith<IllegalStateException> {
                createWithTurnTls(listOf(config), force) {
                    assertEquals(listOf(config), it)
                    error("stop")
                }
            }
        }
        var port = 0
        assertFailsWith<IllegalStateException> {
            createWithTurnTls(listOf(tls), true) {
                val url = it.single().urls.single()
                assertTrue(url.startsWith("turn:127.0.0.1:"))
                port = url.substringAfterLast(':').substringBefore('?').toInt()
                assertEquals(tls.copy(urls = listOf(url)), it.single())
                error("stop")
            }
        }
        assertTrue(port > 0)
        // On Linux close() can return before the thread blocked in accept() releases the port.
        val start = TimeSource.Monotonic.markNow()
        while (true) {
            try {
                ServerSocket(port, 1, localhost).close()
                break
            } catch (busy: BindException) {
                if (start.elapsedNow() >= 2.seconds) throw busy
                Thread.sleep(10)
            }
        }
    }

    @Test
    fun rotationPreservesBridgeAndPropagatesRejection() = runTest {
        val initial = IceServerConfig(listOf(origin), "initial-user", "initial-credential")
        var installed = emptyList<IceServerConfig>()
        var accept = true
        var nativeClosed = false
        val native = object : AnkiPeerConnection {
            override val events = emptyFlow<PeerEvent>()
            override val localFingerprint: String? = null
            override val remoteFingerprint: String? = null
            override fun createDataChannel(label: String, ordered: Boolean, maxRetransmits: Int?): AnkiDataChannel = error("unused")
            override suspend fun createOffer(): String = error("unused")
            override suspend fun createAnswer(): String = error("unused")
            override suspend fun setLocalDescription(type: SignalingSdpType, sdp: String) = Unit
            override suspend fun setRemoteDescription(type: SignalingSdpType, sdp: String) = Unit
            override fun addIceCandidate(candidate: String, sdpMid: String, sdpMLineIndex: Int) = Unit
            override fun attachScreenVideoTrack(fps: Int): LocalVideoTrackHandle? = null
            override suspend fun updateRelayServers(servers: List<IceServerConfig>): Boolean {
                installed = servers
                return accept
            }
            override fun close() { nativeClosed = true }
        }
        val proxy = EffectiveProxy(ProxyMode.Socks5, "127.0.0.1", 1080)
        val peer = createWithTurnTls(listOf(initial), true, proxy) { installed = it; native }
        try {
            val localUrl = installed.single().urls.single()
            assertTrue(localUrl.startsWith("turn:127.0.0.1:"))
            val rotated = initial.copy(username = "rotated-user", credential = "rotated-credential")
            assertTrue(peer.updateRelayServers(listOf(rotated)))
            assertEquals(rotated.copy(urls = listOf(localUrl)), installed.single())
            accept = false
            assertFalse(peer.updateRelayServers(listOf(rotated)))
            assertFalse(peer.updateRelayServers(listOf(rotated.copy(urls = listOf("turn:relay.example.org:3478?transport=udp")))))
            assertFalse(peer.updateRelayServers(listOf(rotated.copy(urls = listOf("turns:other.example.org:443?transport=tcp")))))
            assertFalse(peer.updateRelayServers(emptyList()))
        } finally {
            peer.close()
        }
        assertTrue(nativeClosed)
        assertFalse(peer.updateRelayServers(listOf(initial)))
    }

    @Test
    fun manualProxyNeverFallsBackToNativeIce() {
        val proxy = EffectiveProxy(ProxyMode.Http, "127.0.0.1", 8080)
        for (servers in listOf(
            emptyList(),
            listOf(IceServerConfig(listOf("stun:stun.example.org:3478"), "", "")),
            listOf(IceServerConfig(listOf("turn:relay.example.org:3478?transport=udp"), "user", "credential")),
            listOf(IceServerConfig(listOf("turns:bad@origin.invalid:443?transport=tcp"), "user", "credential")),
        )) {
            assertFailsWith<ProxyFailureException> {
                createWithTurnTls(servers, true, proxy) { error("native ICE must not be used") }
            }
        }
        assertFailsWith<ProxyFailureException> {
            createWithTurnTls(listOf(IceServerConfig(listOf(origin), "user", "credential")), true, proxy.copy(port = 0)) {
                error("invalid proxy must not be ignored")
            }
        }
    }

    @Test
    fun refusesNonTurnTrafficAndNeverSendsAllocationBeforeTlsHandshake() {
        ServerSocket(0, 4, localhost).use { target ->
            TurnTls("localhost", target.localPort).use { tunnel ->
                val port =
                    tunnel.localUrl
                        .substringAfterLast(':')
                        .substringBefore('?')
                        .toInt()
                Socket(localhost, port).use { client ->
                    client.soTimeout = 2000
                    client.getOutputStream().write(ByteArray(20))
                    assertEquals(-1, client.getInputStream().read())
                    target.soTimeout = 200
                    assertFailsWith<SocketTimeoutException> { target.accept() }
                }
                Socket(localhost, port).use { client ->
                    client.soTimeout = 5000
                    val request = byteArrayOf(0, 3, 0, 0, 0x21, 0x12, 0xa4.toByte(), 0x42) + ByteArray(12)
                    client.getOutputStream().write(request)
                    target.soTimeout = 3000
                    target.accept().use { connection ->
                        connection.soTimeout = 3000
                        val input = DataInputStream(connection.getInputStream())
                        assertEquals(22, input.readUnsignedByte()) // TLS handshake, not a plaintext allocation
                        input.readUnsignedShort()
                        val hello = ByteArray(input.readUnsignedShort())
                        input.readFully(hello)
                        assertEquals(1, hello.first().toInt())
                        assertTrue(hello.decodeToString().contains("stun.turn"))
                    }
                    assertEquals(-1, client.getInputStream().read())
                }
            }
        }
    }
}
