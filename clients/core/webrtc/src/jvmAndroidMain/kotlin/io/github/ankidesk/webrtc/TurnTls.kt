package io.github.ankidesk.webrtc

import io.github.ankidesk.domain.session.IceServerConfig
import java.io.Closeable
import java.io.DataInputStream
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.NetworkInterface
import java.net.ServerSocket
import java.net.Socket
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.Semaphore
import javax.net.ssl.SNIHostName
import javax.net.ssl.SSLSocket
import javax.net.ssl.SSLSocketFactory
import kotlin.concurrent.thread

// The native WebRTC builds have their own embedded roots. For the TLS-only file
// attempt let the platform validate the public chain, without ignoring certificate
// errors or changing the WebRTC DTLS session. No listener for direct or UDP ICE.
internal fun createWithTurnTls(
    servers: List<IceServerConfig>,
    forceRelay: Boolean,
    create: (List<IceServerConfig>) -> AnkiPeerConnection,
): AnkiPeerConnection {
    val server = servers.singleOrNull()
    val url = server?.urls?.singleOrNull()
    if (!forceRelay || server == null || url == null) return create(servers)
    val origin = turnTlsOrigin(url) ?: return create(servers)
    val relay = TurnTls(origin.first, origin.second)
    try {
        val peer = create(listOf(server.copy(urls = listOf(relay.localUrl))))
        return object : AnkiPeerConnection by peer {
            override fun close() {
                relay.close()
                peer.close()
            }
        }
    } catch (e: Throwable) {
        relay.close()
        throw e
    }
}

private val endpoint = Regex("turns:([A-Za-z0-9.-]{1,253}):([0-9]{1,5})\\?transport=tcp")

internal fun turnTlsOrigin(url: String): Pair<String, Int>? {
    val (host, port) = endpoint.matchEntire(url)?.destructured ?: return null
    if (port.toInt() !in 1..65535 || runCatching { SNIHostName(host) }.isFailure) return null
    return host to port.toInt()
}

internal class TurnTls(private val host: String, private val port: Int) : Closeable {
    private val listener = ServerSocket(0, 4, InetAddress.getByName("127.0.0.1"))
    private val sockets = ConcurrentHashMap.newKeySet<Socket>()
    private val slots = Semaphore(4)
    val localUrl = "turn:127.0.0.1:${listener.localPort}?transport=tcp"

    init {
        worker {
            while (!listener.isClosed) {
                val client = listener.accept()
                if (!slots.tryAcquire()) {
                    client.close()
                    continue
                }
                worker {
                    try {
                        tracked(client) { forward(client) }
                    } finally {
                        slots.release()
                    }
                }
            }
        }
    }

    private fun worker(block: () -> Unit) {
        thread(isDaemon = true, name = "AnkiDesk TURN TLS") {
            try {
                block()
            } catch (_: java.io.IOException) {
                // Refused connection, certificate rejection and shutdown close this ICE candidate.
            }
        }
    }

    private fun tracked(socket: Socket, block: () -> Unit) {
        sockets.add(socket)
        try {
            socket.use { if (!listener.isClosed) block() }
        } finally {
            sockets.remove(socket)
        }
    }

    private fun forward(client: Socket) {
        // WebRTC may bind a local NIC as its source even for loopback destinations.
        if (!client.inetAddress.isLoopbackAddress && NetworkInterface.getByInetAddress(client.inetAddress) == null) return
        client.soTimeout = 5_000
        client.tcpNoDelay = true
        val input = DataInputStream(client.getInputStream())
        val header = ByteArray(20)
        input.readFully(header)
        // Only a TURN Allocate request can open a stream. No client-selected upstream.
        if (header[0].toInt() != 0 || header[1].toInt() != 3 || header[3].toInt() and 3 != 0 ||
            !header.copyOfRange(4, 8).contentEquals(byteArrayOf(0x21, 0x12, 0xa4.toByte(), 0x42))
        ) {
            return
        }
        val upstream = Socket()
        tracked(upstream) {
            upstream.tcpNoDelay = true
            upstream.soTimeout = 7_000
            upstream.connect(InetSocketAddress(host, port), 5_000)
            val factory = SSLSocketFactory.getDefault() as SSLSocketFactory
            val secure = factory.createSocket(upstream, host, port, true) as SSLSocket
            secure.use { tls ->
                tls.sslParameters =
                    tls.sslParameters.apply {
                        endpointIdentificationAlgorithm = "HTTPS"
                        serverNames = listOf(SNIHostName(host))
                        applicationProtocols = arrayOf("stun.turn")
                    }
                tls.startHandshake()
                tls.soTimeout = 120_000
                client.soTimeout = 120_000
                val out = tls.outputStream
                out.write(header)
                worker {
                    try {
                        input.copyTo(out, 32 * 1024)
                    } finally {
                        upstream.close()
                    }
                }
                tls.inputStream.copyTo(client.getOutputStream(), 32 * 1024)
            }
        }
    }

    override fun close() {
        listener.close()
        sockets.forEach { runCatching { it.close() } }
    }
}
