package io.github.ankidesk.webrtc

import io.github.ankidesk.domain.session.EffectiveProxy
import io.github.ankidesk.domain.session.ProxyMode
import java.io.DataInputStream
import java.net.InetAddress
import java.net.ServerSocket
import java.net.Socket
import java.util.Base64
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import kotlin.concurrent.thread
import kotlin.test.Test
import kotlin.test.assertTrue

class TurnTlsProxyTest {
    private val allocateHeader =
        byteArrayOf(
            0x00, 0x03, 0x00, 0x00,
            0x21, 0x12, 0xa4.toByte(), 0x42,
            1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12,
        )

    @Test
    fun turnTlsDialsHttpConnectWithAuth() {
        val server = ServerSocket(0, 4, InetAddress.getByName("127.0.0.1"))
        val sawConnect = AtomicBoolean(false)
        val done = CountDownLatch(1)
        val expected = "Proxy-Authorization: Basic ${Base64.getEncoder().encodeToString("alice:secret".encodeToByteArray())}"
        val t =
            thread(isDaemon = true) {
                runCatching {
                    server.accept().use { cli ->
                        val sb = StringBuilder()
                        val inp = cli.getInputStream()
                        while (sb.length < 4096 && !sb.endsWith("\r\n\r\n")) {
                            val ch = inp.read()
                            if (ch < 0) break
                            sb.append(ch.toChar())
                        }
                        if ("CONNECT turn.cloudflare.com:443" in sb.toString() && expected in sb.toString()) {
                            sawConnect.set(true)
                        }
                        cli.getOutputStream().write("HTTP/1.1 502 Bad Gateway\r\nContent-Length: 0\r\n\r\n".encodeToByteArray())
                        cli.getOutputStream().flush()
                        done.countDown()
                    }
                }
            }
        val relay = TurnTls("turn.cloudflare.com", 443, EffectiveProxy(ProxyMode.Http, "127.0.0.1", server.localPort, "alice", "secret"))
        try {
            val localPort = relay.localUrl.substringAfterLast(':').substringBefore('?').toInt()
            Socket("127.0.0.1", localPort).use { client ->
                client.getOutputStream().write(allocateHeader)
                client.getOutputStream().flush()
                assertTrue(done.await(4, TimeUnit.SECONDS))
            }
            assertTrue(sawConnect.get(), "Expected TurnTls to send HTTP CONNECT with Basic auth")
        } finally {
            relay.close()
            server.close()
            t.join(2_000)
        }
    }

    @Test
    fun turnTlsDialsSocks5hWithRemoteDomainAndAuth() {
        val server = ServerSocket(0, 4, InetAddress.getByName("127.0.0.1"))
        val sawDomainAndAuth = AtomicBoolean(false)
        val done = CountDownLatch(1)
        val t =
            thread(isDaemon = true) {
                runCatching {
                    server.accept().use { cli ->
                        val inp = DataInputStream(cli.getInputStream())
                        val out = cli.getOutputStream()
                        inp.readUnsignedByte() // 5
                        val n = inp.readUnsignedByte()
                        inp.readFully(ByteArray(n))
                        out.write(byteArrayOf(5, 2))
                        out.flush()
                        inp.readUnsignedByte() // 1
                        val u = ByteArray(inp.readUnsignedByte()).also(inp::readFully).decodeToString()
                        val p = ByteArray(inp.readUnsignedByte()).also(inp::readFully).decodeToString()
                        out.write(byteArrayOf(1, 0))
                        out.flush()
                        inp.readUnsignedByte() // 5
                        inp.readUnsignedByte() // 1
                        inp.readUnsignedByte() // 0
                        val atyp = inp.readUnsignedByte()
                        val host = if (atyp == 3) ByteArray(inp.readUnsignedByte()).also(inp::readFully).decodeToString() else ""
                        inp.readFully(ByteArray(2))
                        if (u == "bob" && p == "pw123" && host == "turn.cloudflare.com") {
                            sawDomainAndAuth.set(true)
                        }
                        out.write(byteArrayOf(5, 4, 0, 1, 0, 0, 0, 0, 0, 0))
                        out.flush()
                        done.countDown()
                    }
                }
            }
        val relay = TurnTls("turn.cloudflare.com", 443, EffectiveProxy(ProxyMode.Socks5, "127.0.0.1", server.localPort, "bob", "pw123"))
        try {
            val localPort = relay.localUrl.substringAfterLast(':').substringBefore('?').toInt()
            Socket("127.0.0.1", localPort).use { client ->
                client.getOutputStream().write(allocateHeader)
                client.getOutputStream().flush()
                assertTrue(done.await(4, TimeUnit.SECONDS))
            }
            assertTrue(sawDomainAndAuth.get(), "Expected TurnTls to send SOCKS5h RFC 1929 auth + ATYP=0x03 domain")
        } finally {
            relay.close()
            server.close()
            t.join(2_000)
        }
    }
}
