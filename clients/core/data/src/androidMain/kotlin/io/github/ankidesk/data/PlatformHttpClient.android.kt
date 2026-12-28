package io.github.ankidesk.data

import io.ktor.client.engine.HttpClientEngine
import io.ktor.client.engine.okhttp.OkHttp
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.withContext
import okhttp3.Credentials
import okhttp3.Dns
import okhttp3.OkHttpClient
import io.github.ankidesk.domain.session.EffectiveProxy
import io.github.ankidesk.domain.session.ProxyFailureException
import io.github.ankidesk.domain.session.ProxyMode
import java.io.BufferedInputStream
import java.io.DataInputStream
import java.io.IOException
import java.net.InetAddress
import java.net.InetSocketAddress
import java.net.Proxy
import java.net.ProxySelector
import java.net.Socket
import java.net.URI
import java.util.Base64
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.atomic.AtomicInteger
import javax.net.SocketFactory
import javax.net.ssl.SNIHostName
import javax.net.ssl.SSLSocket
import javax.net.ssl.SSLSocketFactory
import kotlin.time.TimeSource

internal actual fun createPlatformHttpEngine(proxy: EffectiveProxy): HttpClientEngine =
    OkHttp.create {
        config {
            configureProxy(proxy)
        }
    }

private fun OkHttpClient.Builder.configureProxy(proxy: EffectiveProxy) {
    when (proxy.mode) {
        ProxyMode.Direct -> proxy(Proxy.NO_PROXY)
        ProxyMode.System -> Unit // Default OkHttp uses ProxySelector.getDefault() (static + PAC).
        ProxyMode.Http -> {
            if (!proxy.isManualActive) {
                proxy(Proxy.NO_PROXY)
                return
            }
            proxy(Proxy(Proxy.Type.HTTP, InetSocketAddress(proxy.host, proxy.port)))
            if (proxy.username.isNotEmpty() || proxy.password.isNotEmpty()) {
                val credential = Credentials.basic(proxy.username, proxy.password)
                proxyAuthenticator { _, response ->
                    if (response.request.header("Proxy-Authorization") != null) {
                        null // Avoid infinite 407 retry loop on wrong credentials.
                    } else {
                        response.request
                            .newBuilder()
                            .header("Proxy-Authorization", credential)
                            .build()
                    }
                }
            }
        }

        ProxyMode.Socks5 -> {
            if (!proxy.isManualActive) {
                proxy(Proxy.NO_PROXY)
                return
            }
            // Bypass OkHttp's built-in SOCKS and local DNS resolution so hostnames are
            // sent verbatim as ATYP=0x03 over RFC 1928/1929 SOCKS5h while TLS SNI stays intact.
            val remoteDns = Socks5RemoteDns()
            proxy(Proxy.NO_PROXY)
            dns(remoteDns)
            socketFactory(Socks5SocketFactory(proxy, remoteDns))
        }
    }
}

/** Maps hostnames to synthetic benchmark-only IPv4 placeholders (198.18.x.y) for socks5h. */
private class Socks5RemoteDns : Dns {
    private val hostToIp = ConcurrentHashMap<String, InetAddress>()
    private val ipToHost = ConcurrentHashMap<String, String>()
    private val counter = AtomicInteger(1)

    override fun lookup(hostname: String): List<InetAddress> {
        val existing = hostToIp[hostname]
        if (existing != null) return listOf(existing)
        val id = counter.getAndIncrement()
        val third = (id / 254) and 0xff
        val fourth = 1 + (id % 254)
        val octets = byteArrayOf(198.toByte(), 18, third.toByte(), fourth.toByte())
        val addr = InetAddress.getByAddress(hostname, octets)
        hostToIp.putIfAbsent(hostname, addr)?.let { return listOf(it) }
        ipToHost[addr.hostAddress ?: ""] = hostname
        return listOf(addr)
    }

    fun originalHost(address: InetAddress?): String? {
        if (address == null) return null
        val mapped = ipToHost[address.hostAddress ?: ""]
        if (mapped != null) return mapped
        return address.hostName.takeIf { it.isNotBlank() }
    }
}

private class Socks5SocketFactory(
    private val proxy: EffectiveProxy,
    private val remoteDns: Socks5RemoteDns,
) : SocketFactory() {
    override fun createSocket(): Socket = Socks5ProxySocket(proxy, remoteDns)

    override fun createSocket(host: String, port: Int): Socket =
        Socks5ProxySocket(proxy, remoteDns).also { it.connect(InetSocketAddress.createUnresolved(host, port)) }

    override fun createSocket(host: String, port: Int, localHost: InetAddress, localPort: Int): Socket =
        createSocket(host, port)

    override fun createSocket(host: InetAddress, port: Int): Socket =
        Socks5ProxySocket(proxy, remoteDns).also { it.connect(InetSocketAddress(host, port)) }

    override fun createSocket(address: InetAddress, port: Int, localAddress: InetAddress, localPort: Int): Socket =
        createSocket(address, port)
}

private class Socks5ProxySocket(
    private val proxy: EffectiveProxy,
    private val remoteDns: Socks5RemoteDns,
) : Socket() {
    override fun connect(endpoint: java.net.SocketAddress, timeout: Int) {
        val target = endpoint as? InetSocketAddress ?: throw IOException("Unsupported address")
        val targetHost =
            if (target.isUnresolved) {
                target.hostString
            } else {
                remoteDns.originalHost(target.address) ?: target.hostString
            }
        val connectTimeout = if (timeout > 0) timeout else 6_000
        super.connect(InetSocketAddress(proxy.host, proxy.port), connectTimeout)
        val prevTimeout = soTimeout
        try {
            soTimeout = connectTimeout
            performSocks5Handshake(this, targetHost, target.port, proxy.username, proxy.password)
        } finally {
            runCatching { soTimeout = prevTimeout }
        }
    }
}

private fun performSocks5Handshake(
    socket: Socket,
    targetHost: String,
    targetPort: Int,
    username: String,
    password: String,
) {
    val input = DataInputStream(BufferedInputStream(socket.getInputStream()))
    val out = socket.getOutputStream()
    val useAuth = username.isNotEmpty() || password.isNotEmpty()
    if (useAuth) {
        out.write(byteArrayOf(0x05, 0x02, 0x00, 0x02))
    } else {
        out.write(byteArrayOf(0x05, 0x01, 0x00))
    }
    out.flush()
    val ver = input.readUnsignedByte()
    val method = input.readUnsignedByte()
    if (ver != 0x05) throw ProxyFailureException("proxy-unreachable")
    if (method == 0xFF) throw ProxyFailureException("proxy-auth-failed")
    if (method == 0x02) {
        val uBytes = username.encodeToByteArray()
        val pBytes = password.encodeToByteArray()
        if (uBytes.size > 255 || pBytes.size > 255) throw ProxyFailureException("proxy-auth-failed")
        out.write(byteArrayOf(0x01, uBytes.size.toByte()))
        out.write(uBytes)
        out.write(byteArrayOf(pBytes.size.toByte()))
        out.write(pBytes)
        out.flush()
        val aVer = input.readUnsignedByte()
        val status = input.readUnsignedByte()
        if (aVer != 0x01 || status != 0x00) throw ProxyFailureException("proxy-auth-failed")
    } else if (method != 0x00) {
        throw ProxyFailureException("proxy-unreachable")
    }

    val hostBytes = targetHost.encodeToByteArray()
    if (hostBytes.isEmpty() || hostBytes.size > 255) throw ProxyFailureException("invalid-proxy")
    out.write(byteArrayOf(0x05, 0x01, 0x00, 0x03, hostBytes.size.toByte()))
    out.write(hostBytes)
    out.write(byteArrayOf(((targetPort shr 8) and 0xff).toByte(), (targetPort and 0xff).toByte()))
    out.flush()

    val rVer = input.readUnsignedByte()
    val rep = input.readUnsignedByte()
    input.readUnsignedByte() // RSV
    val atyp = input.readUnsignedByte()
    when (atyp) {
        0x01 -> input.readFully(ByteArray(4))
        0x04 -> input.readFully(ByteArray(16))
        0x03 -> input.readFully(ByteArray(input.readUnsignedByte()))
        else -> throw ProxyFailureException("proxy-unreachable")
    }
    input.readFully(ByteArray(2))
    if (rVer != 0x05 || rep != 0x00) {
        throw IOException("SOCKS5 CONNECT failed: rep=$rep")
    }
}

private fun performHttpConnect(socket: Socket, targetHost: String, targetPort: Int, username: String, password: String) {
    val out = socket.getOutputStream()
    val authHeader =
        if (username.isNotEmpty() || password.isNotEmpty()) {
            val encoded = Base64.getEncoder().encodeToString("$username:$password".encodeToByteArray())
            "Proxy-Authorization: Basic $encoded\r\n"
        } else {
            ""
        }
    val req = "CONNECT $targetHost:$targetPort HTTP/1.1\r\nHost: $targetHost:$targetPort\r\n${authHeader}Connection: keep-alive\r\n\r\n"
    out.write(req.encodeToByteArray())
    out.flush()

    val input = socket.getInputStream()
    val header = StringBuilder()
    var prev = 0
    while (header.length < 16_384) {
        val ch = input.read()
        if (ch < 0) throw ProxyFailureException("proxy-unreachable")
        header.append(ch.toChar())
        if (ch == '\n'.code && header.endsWith("\r\n\r\n")) break
        prev = ch
    }
    val statusLine = header.lineSequence().firstOrNull().orEmpty()
    val code = statusLine.split(' ').getOrNull(1)?.toIntOrNull() ?: 0
    if (code == 407) throw ProxyFailureException("proxy-auth-failed")
    if (code !in 200..299) throw ProxyFailureException("proxy-unreachable")
    @Suppress("UNUSED_EXPRESSION")
    prev
}

internal actual suspend fun probeTurnTlsThroughProxy(
    host: String,
    port: Int,
    proxy: EffectiveProxy,
    timeoutMillis: Long,
): Result<Long> =
    withContext(Dispatchers.IO) {
        val mark = TimeSource.Monotonic.markNow()
        val timeout = timeoutMillis.toInt().coerceIn(500, 15_000)
        runCatching {
            val raw = openTunnelSocket(host, port, proxy, timeout)
            raw.use { tcp ->
                val factory = SSLSocketFactory.getDefault() as SSLSocketFactory
                val tls = factory.createSocket(tcp, host, port, true) as SSLSocket
                tls.use { secure ->
                    secure.sslParameters =
                        secure.sslParameters.apply {
                            endpointIdentificationAlgorithm = "HTTPS"
                            serverNames = listOf(SNIHostName(host))
                            applicationProtocols = arrayOf("stun.turn")
                        }
                    secure.startHandshake()
                }
            }
            mark.elapsedNow().inWholeMilliseconds
        }
    }

private fun openTunnelSocket(host: String, port: Int, proxy: EffectiveProxy, timeoutMs: Int): Socket {
    val resolved =
        when (proxy.mode) {
            ProxyMode.Direct -> EffectiveProxy(ProxyMode.Direct)
            ProxyMode.System -> {
                val chosen =
                    runCatching {
                        ProxySelector.getDefault()?.select(URI("https://$host:$port"))?.firstOrNull()
                    }.getOrNull()
                if (chosen == null || chosen.type() == Proxy.Type.DIRECT) {
                    EffectiveProxy(ProxyMode.Direct)
                } else {
                    val addr = chosen.address() as? InetSocketAddress
                    if (addr == null) {
                        EffectiveProxy(ProxyMode.Direct)
                    } else {
                        val m = if (chosen.type() == Proxy.Type.SOCKS) ProxyMode.Socks5 else ProxyMode.Http
                        EffectiveProxy(m, addr.hostString, addr.port)
                    }
                }
            }

            else -> proxy
        }
    val socket = Socket()
    socket.tcpNoDelay = true
    socket.soTimeout = timeoutMs
    return try {
        if (!resolved.isManualActive) {
            socket.connect(InetSocketAddress(host, port), timeoutMs)
        } else {
            socket.connect(InetSocketAddress(resolved.host, resolved.port), timeoutMs)
            when (resolved.mode) {
                ProxyMode.Http -> performHttpConnect(socket, host, port, resolved.username, resolved.password)
                ProxyMode.Socks5 -> performSocks5Handshake(socket, host, port, resolved.username, resolved.password)
                else -> Unit
            }
        }
        socket
    } catch (e: Exception) {
        runCatching { socket.close() }
        throw e
    }
}
