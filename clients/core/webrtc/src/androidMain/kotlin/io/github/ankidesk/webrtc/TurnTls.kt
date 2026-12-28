package io.github.ankidesk.webrtc

import io.github.ankidesk.domain.session.EffectiveProxy
import io.github.ankidesk.domain.session.IceServerConfig
import io.github.ankidesk.domain.session.ProxyFailureException
import io.github.ankidesk.domain.session.ProxyMode
import java.io.BufferedInputStream
import java.io.Closeable
import java.io.DataInputStream
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.NetworkInterface
import java.net.Proxy
import java.net.ProxySelector
import java.net.ServerSocket
import java.net.Socket
import java.net.URI
import java.util.Base64
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.Semaphore
import javax.net.ssl.SNIHostName
import javax.net.ssl.SSLSocket
import javax.net.ssl.SSLSocketFactory
import kotlin.concurrent.thread

// The native WebRTC builds have their own embedded roots. For the TLS-only file
// attempt and proxied WebRTC sessions, let the platform validate the public chain
// and tunnel TURN/TLS through any active HTTP/SOCKS5/system proxy.
internal fun createWithTurnTls(
    servers: List<IceServerConfig>,
    forceRelay: Boolean,
    proxy: EffectiveProxy = EffectiveProxy(),
    create: (List<IceServerConfig>) -> AnkiPeerConnection,
): AnkiPeerConnection {
    if (proxy.mode.isManual && !proxy.isManualActive) throw ProxyFailureException("invalid-proxy")
    val hasTurn = servers.any { cfg -> cfg.urls.any(::isTurnUrl) }
    // A STUN-only direct session must not escape a configured manual proxy.
    if (proxy.mode.isManual && !hasTurn) throw ProxyFailureException("relay-unavailable")
    val origin = bridgeOrigin(servers, forceRelay, proxy)
    val relay = origin?.let { TurnTls(it.first, it.second, proxy) }
    fun endpoints(configs: List<IceServerConfig>): List<IceServerConfig> {
        if (relay == null) return configs
        val server = configs.first { cfg -> cfg.urls.any { turnTlsOrigin(it) == origin } }
        return listOf(server.copy(urls = listOf(relay.localUrl)))
    }
    try {
        val peer = create(endpoints(servers))
        return object : AnkiPeerConnection by peer {
            private val lifecycle = kotlinx.coroutines.sync.Mutex()
            private val closed = java.util.concurrent.atomic.AtomicBoolean(false)

            override suspend fun updateRelayServers(servers: List<IceServerConfig>): Boolean {
                lifecycle.lock()
                try {
                    if (closed.get() || servers.none { cfg -> cfg.urls.any(::isTurnUrl) }) return false
                    // Keep the loopback listener and proxy policy across credential rotation.
                    // Origin/transport changes need a rebuilt peer; never pass public URLs
                    // straight into native WebRTC when a bridge was selected.
                    val replacementOrigin = runCatching { bridgeOrigin(servers, forceRelay, proxy) }.getOrElse { return false }
                    if (replacementOrigin != origin) return false
                    return peer.updateRelayServers(endpoints(servers))
                } finally {
                    lifecycle.unlock()
                }
            }

            override fun close() {
                if (!closed.compareAndSet(false, true)) return
                try {
                    peer.close()
                } finally {
                    relay?.close()
                }
            }
        }
    } catch (e: Throwable) {
        relay?.close()
        throw e
    }
}

private fun bridgeOrigin(servers: List<IceServerConfig>, forceRelay: Boolean, proxy: EffectiveProxy): Pair<String, Int>? {
    val hasTurn = servers.any { cfg -> cfg.urls.any(::isTurnUrl) }
    val required = (proxy.isNonDirect && hasTurn) ||
        (forceRelay && servers.singleOrNull()?.urls?.singleOrNull()?.startsWith("turns:", ignoreCase = true) == true)
    if (!required) return null
    return servers.firstNotNullOfOrNull { cfg -> cfg.urls.firstNotNullOfOrNull(::turnTlsOrigin) }
        ?: throw ProxyFailureException("relay-unavailable")
}

private val endpoint = Regex("turns:([A-Za-z0-9.-]{1,253}):([0-9]{1,5})\\?transport=tcp")

internal fun turnTlsOrigin(url: String): Pair<String, Int>? {
    val (host, port) = endpoint.matchEntire(url)?.destructured ?: return null
    if (port.toInt() !in 1..65535 || runCatching { SNIHostName(host) }.isFailure) return null
    return host to port.toInt()
}

internal class TurnTls(
    private val host: String,
    private val port: Int,
    private val proxy: EffectiveProxy = EffectiveProxy(),
) : Closeable {
    init {
        require(!proxy.mode.isManual || proxy.isManualActive) { "invalid-proxy" }
    }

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
            } catch (_: ProxyFailureException) {
                // Authentication/tunnelling failure closes this candidate without direct fallback.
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
            val resolved = resolveProxyFor(host, port, proxy)
            if (!resolved.isManualActive) {
                upstream.connect(InetSocketAddress(host, port), 5_000)
            } else {
                upstream.connect(InetSocketAddress(resolved.host, resolved.port), 5_000)
                when (resolved.mode) {
                    ProxyMode.Http -> tunnelHttpConnect(upstream, host, port, resolved.username, resolved.password)
                    ProxyMode.Socks5 -> tunnelSocks5h(upstream, host, port, resolved.username, resolved.password)
                    else -> Unit
                }
            }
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

private fun resolveProxyFor(host: String, port: Int, proxy: EffectiveProxy): EffectiveProxy =
    when (proxy.mode) {
        ProxyMode.Direct -> EffectiveProxy(ProxyMode.Direct)
        ProxyMode.System -> {
            val chosen =
                try {
                    ProxySelector.getDefault()?.select(URI("https://$host:$port"))?.firstOrNull()
                } catch (e: Exception) {
                    throw ProxyFailureException("proxy-unreachable", e)
                }
            if (chosen == null || chosen.type() == Proxy.Type.DIRECT) {
                EffectiveProxy(ProxyMode.Direct)
            } else {
                val addr = chosen.address() as? InetSocketAddress
                if (addr == null || addr.hostString.isBlank() || addr.port !in 1..65535) {
                    throw ProxyFailureException("invalid-proxy")
                } else {
                    EffectiveProxy(if (chosen.type() == Proxy.Type.SOCKS) ProxyMode.Socks5 else ProxyMode.Http, addr.hostString, addr.port)
                }
            }
        }

        else -> proxy
    }

private fun tunnelHttpConnect(socket: Socket, targetHost: String, targetPort: Int, username: String, password: String) {
    val out = socket.outputStream
    val auth =
        if (username.isNotEmpty() || password.isNotEmpty()) {
            "Proxy-Authorization: Basic ${Base64.getEncoder().encodeToString("$username:$password".encodeToByteArray())}\r\n"
        } else {
            ""
        }
    out.write("CONNECT $targetHost:$targetPort HTTP/1.1\r\nHost: $targetHost:$targetPort\r\n${auth}Connection: keep-alive\r\n\r\n".encodeToByteArray())
    out.flush()
    val input = socket.inputStream
    val sb = StringBuilder()
    while (sb.length < 16_384) {
        val ch = input.read()
        if (ch < 0) throw ProxyFailureException("proxy-unreachable")
        sb.append(ch.toChar())
        if (ch == '\n'.code && sb.endsWith("\r\n\r\n")) break
    }
    val code = sb.lineSequence().firstOrNull()?.split(' ')?.getOrNull(1)?.toIntOrNull() ?: 0
    if (code == 407) throw ProxyFailureException("proxy-auth-failed")
    if (code !in 200..299) throw ProxyFailureException("proxy-unreachable")
}

private fun tunnelSocks5h(socket: Socket, targetHost: String, targetPort: Int, username: String, password: String) {
    val input = DataInputStream(BufferedInputStream(socket.inputStream))
    val out = socket.outputStream
    val useAuth = username.isNotEmpty() || password.isNotEmpty()
    out.write(if (useAuth) byteArrayOf(0x05, 0x02, 0x00, 0x02) else byteArrayOf(0x05, 0x01, 0x00))
    out.flush()
    if (input.readUnsignedByte() != 0x05) throw ProxyFailureException("proxy-unreachable")
    when (input.readUnsignedByte()) {
        0x00 -> Unit
        0x02 -> {
            val u = username.encodeToByteArray()
            val p = password.encodeToByteArray()
            if (u.size > 255 || p.size > 255) throw ProxyFailureException("proxy-auth-failed")
            out.write(byteArrayOf(0x01, u.size.toByte()))
            out.write(u)
            out.write(byteArrayOf(p.size.toByte()))
            out.write(p)
            out.flush()
            if (input.readUnsignedByte() != 0x01 || input.readUnsignedByte() != 0x00) {
                throw ProxyFailureException("proxy-auth-failed")
            }
        }

        0xFF -> throw ProxyFailureException("proxy-auth-failed")
        else -> throw ProxyFailureException("proxy-unreachable")
    }
    val h = targetHost.encodeToByteArray()
    if (h.isEmpty() || h.size > 255) throw ProxyFailureException("invalid-proxy")
    out.write(byteArrayOf(0x05, 0x01, 0x00, 0x03, h.size.toByte()))
    out.write(h)
    out.write(byteArrayOf(((targetPort shr 8) and 0xff).toByte(), (targetPort and 0xff).toByte()))
    out.flush()
    val rVer = input.readUnsignedByte()
    val rep = input.readUnsignedByte()
    input.readUnsignedByte()
    when (input.readUnsignedByte()) {
        0x01 -> input.readFully(ByteArray(4))
        0x04 -> input.readFully(ByteArray(16))
        0x03 -> input.readFully(ByteArray(input.readUnsignedByte()))
        else -> throw ProxyFailureException("proxy-unreachable")
    }
    input.readFully(ByteArray(2))
    if (rVer != 0x05 || rep != 0x00) throw ProxyFailureException("proxy-unreachable")
}
