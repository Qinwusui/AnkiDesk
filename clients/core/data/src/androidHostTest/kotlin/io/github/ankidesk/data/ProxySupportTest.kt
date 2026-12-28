package io.github.ankidesk.data

import io.ktor.client.engine.mock.MockEngine
import io.ktor.client.engine.mock.respond
import io.ktor.client.request.get
import io.ktor.http.HttpStatusCode
import kotlinx.coroutines.test.runTest
import io.github.ankidesk.domain.session.EffectiveProxy
import io.github.ankidesk.domain.session.ProxyConfig
import io.github.ankidesk.domain.session.ProxyMode
import io.github.ankidesk.domain.session.ProxyUriParser
import java.io.DataInputStream
import java.net.InetAddress
import java.net.ServerSocket
import java.util.Base64
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger
import kotlin.concurrent.thread
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFalse
import kotlin.test.assertNotNull
import kotlin.test.assertNull
import kotlin.test.assertTrue

class ProxySupportTest {
    @Test
    fun parseUriVariants() {
        val http = ProxyUriParser.parse("http://alice:p%40ss@127.0.0.1:8080")
        assertNotNull(http)
        assertEquals(ProxyMode.Http, http.mode)
        assertEquals("127.0.0.1", http.host)
        assertEquals(8080, http.port)
        assertEquals("alice", http.username)
        assertEquals("p@ss", http.password)

        val v6 = ProxyUriParser.parse("socks5://bob:sec@[::1]:1080/path?x=1")
        assertNotNull(v6)
        assertEquals(ProxyMode.Socks5, v6.mode)
        assertEquals("::1", v6.host)
        assertEquals(1080, v6.port)
        assertEquals("bob", v6.username)
        assertEquals("sec", v6.password)

        val socks5h = ProxyUriParser.parse("socks5h://proxy.example.com:1081")
        assertNotNull(socks5h)
        assertEquals(ProxyMode.Socks5, socks5h.mode)
        assertEquals("proxy.example.com", socks5h.host)
        assertEquals(1081, socks5h.port)

        val bare = ProxyUriParser.parse("192.0.2.1:7890", fallbackMode = ProxyMode.Http)
        assertNotNull(bare)
        assertEquals(ProxyMode.Http, bare.mode)
        assertEquals(7890, bare.port)

        assertNull(ProxyUriParser.parse("ftp://127.0.0.1:21"))
        assertNull(ProxyUriParser.parse("http://127.0.0.1:0"))
        assertNull(ProxyUriParser.parse("http://bad.invalid host:8080"))
        assertNull(ProxyUriParser.parse("http://user:bad\r\npass@127.0.0.1:8080"))
    }

    @Test
    fun storeWipesPasswordOnDirectAndSystem() {
        val store = InMemoryProxyStore()
        val saved = store.save(ProxyConfig(ProxyMode.Http, "127.0.0.1", 8080, "u", "secret"), keepSavedPassword = false)
        assertTrue(saved.hasPassword)
        assertEquals("secret", store.load().password)

        val kept = store.save(ProxyConfig(ProxyMode.Socks5, "127.0.0.1", 1080, "u"), keepSavedPassword = true)
        assertTrue(kept.hasPassword)
        assertEquals("secret", store.load().password)

        val sys = store.save(ProxyConfig(ProxyMode.System), keepSavedPassword = true)
        assertFalse(sys.hasPassword)
        assertEquals("", store.load().password)

        store.save(ProxyConfig(ProxyMode.Http, "127.0.0.1", 8080, "u", "pw2"), keepSavedPassword = false)
        val direct = store.save(ProxyConfig(ProxyMode.Direct), keepSavedPassword = true)
        assertFalse(direct.hasPassword)
        assertEquals("", store.load().password)
    }

    @Test
    fun proxyManagerGateDegradeAndRetry() =
        runTest {
            val store = InMemoryProxyStore()
            val controlStatus = AtomicInteger(200)
            val manager =
                ProxyManager(
                    store = store,
                    engineFactory = {
                        MockEngine { _ ->
                            respond(content = """{"version":"test"}""", status = HttpStatusCode.fromValue(controlStatus.get()))
                        }
                    },
                    relayProbe = { _, _, _, _ -> Result.failure(IllegalStateException("relay down")) },
                )
            try {
                val draft = ProxyConfig(ProxyMode.Http, "127.0.0.1", 8888, "alice", "pw")
                // Untested manual config must be rejected.
                assertFalse(manager.applyConfig(draft, keepSavedPassword = false))

                // Failed control check must still reject save.
                controlStatus.set(407)
                val failed = manager.testConnection(draft, keepSavedPassword = false, serverUrl = "https://example.invalid")
                assertFalse(failed.controlOk)
                assertEquals("proxy-auth-failed", failed.controlError)
                assertFalse(manager.applyConfig(draft, keepSavedPassword = false))

                // Control OK allows save even when relay warns.
                controlStatus.set(200)
                val ok = manager.testConnection(draft, keepSavedPassword = false, serverUrl = "https://example.invalid")
                assertTrue(ok.controlOk)
                assertFalse(ok.relayOk)
                assertTrue(manager.applyConfig(draft, keepSavedPassword = false))
                assertEquals(ProxyMode.Http, manager.effectiveProxy().mode)

                // API 401 must NOT be classified as a proxy error.
                assertNull(classifyProxyException(IllegalStateException("HTTP 401 Unauthorized"), manager.effectiveProxy()))

                // Runtime proxy failure degrades without deleting saved config.
                manager.reportRuntimeFailure("proxy-unreachable")
                assertTrue(manager.state.value.degraded)
                assertEquals(ProxyMode.Direct, manager.effectiveProxy().mode)
                assertEquals(ProxyMode.Http, manager.state.value.saved.mode)

                // Retry recovers once control succeeds again.
                val retry = manager.retry("https://example.invalid")
                assertTrue(retry.controlOk)
                assertFalse(manager.state.value.degraded)
                assertEquals(ProxyMode.Http, manager.effectiveProxy().mode)
            } finally {
                manager.close()
            }
        }

    @Test
    fun okHttpRoutesViaHttpConnectWith407Auth() =
        runTest {
            val server = ServerSocket(0, 8, InetAddress.getByName("127.0.0.1"))
            val sawAuth = AtomicBoolean(false)
            val requestCount = AtomicInteger(0)
            val expected = "Proxy-Authorization: Basic ${Base64.getEncoder().encodeToString("alice:secret".encodeToByteArray())}"
            val stop = AtomicBoolean(false)
            val t =
                thread(isDaemon = true) {
                    while (!stop.get() && !server.isClosed) {
                        val cli = runCatching { server.accept() }.getOrNull() ?: break
                        cli.use { sock ->
                            sock.soTimeout = 3_000
                            val buf = StringBuilder()
                            val inp = sock.getInputStream()
                            while (buf.length < 8192 && !buf.endsWith("\r\n\r\n")) {
                                val ch = inp.read()
                                if (ch < 0) break
                                buf.append(ch.toChar())
                            }
                            requestCount.incrementAndGet()
                            val req = buf.toString()
                            if (req.startsWith("CONNECT unresolvable.invalid:9443 ") && expected in req) {
                                sawAuth.set(true)
                                sock.getOutputStream().write("HTTP/1.1 200 Connection Established\r\n\r\n".encodeToByteArray())
                            } else {
                                sock.getOutputStream().write(
                                    (
                                        "HTTP/1.1 407 Proxy Authentication Required\r\n" +
                                            "Proxy-Authenticate: Basic realm=\"test\"\r\n" +
                                            "Content-Length: 0\r\nConnection: close\r\n\r\n"
                                    ).encodeToByteArray(),
                                )
                            }
                            sock.getOutputStream().flush()
                        }
                    }
                }
            val client =
                createAnkiHttpClient(
                    createPlatformHttpEngine(EffectiveProxy(ProxyMode.Http, "127.0.0.1", server.localPort, "alice", "secret")),
                    requestTimeoutMs = 4_000L,
                    connectTimeoutMs = 4_000L,
                )
            val badClient =
                createAnkiHttpClient(
                    createPlatformHttpEngine(EffectiveProxy(ProxyMode.Http, "127.0.0.1", server.localPort, "alice", "wrong")),
                    requestTimeoutMs = 4_000L,
                    connectTimeoutMs = 4_000L,
                )
            try {
                // OkHttp 5 sends Basic Proxy-Authorization preemptively on CONNECT (or after a 407).
                val err = runCatching { client.get("https://unresolvable.invalid:9443/v1/version") }.exceptionOrNull()
                assertTrue(sawAuth.get(), "Expected CONNECT with Basic Proxy-Authorization; err=${err?.message}")
                val afterOk = requestCount.get()
                val badErr = runCatching { badClient.get("https://unresolvable.invalid:9443/v1/version") }.exceptionOrNull()
                assertNotNull(badErr)
                assertEquals("proxy-auth-failed", classifyProxyException(badErr, EffectiveProxy(ProxyMode.Http, "127.0.0.1", server.localPort, "alice", "wrong")))
                assertTrue(requestCount.get() - afterOk <= 2, "Expected no infinite 407 retry loop")
            } finally {
                stop.set(true)
                runCatching { client.close() }
                runCatching { badClient.close() }
                runCatching { server.close() }
                t.join(2_000)
            }
        }

    @Test
    fun okHttpRoutesViaSocks5hWithRemoteDomainAndAuth() =
        runTest {
            val server = ServerSocket(0, 8, InetAddress.getByName("127.0.0.1"))
            val sawValidAuth = AtomicBoolean(false)
            val sawRemoteDomain = AtomicBoolean(false)
            val stop = AtomicBoolean(false)
            val t =
                thread(isDaemon = true) {
                    while (!stop.get() && !server.isClosed) {
                        val cli = runCatching { server.accept() }.getOrNull() ?: break
                        cli.use { sock ->
                            sock.soTimeout = 3_000
                            val inp = DataInputStream(sock.getInputStream())
                            val out = sock.getOutputStream()
                            val ver = inp.readUnsignedByte()
                            val nMethods = inp.readUnsignedByte()
                            inp.readFully(ByteArray(nMethods))
                            if (ver != 5) return@use
                            out.write(byteArrayOf(5, 2))
                            out.flush()
                            inp.readUnsignedByte() // auth version 1
                            val uLen = inp.readUnsignedByte()
                            val u = ByteArray(uLen).also(inp::readFully).decodeToString()
                            val pLen = inp.readUnsignedByte()
                            val p = ByteArray(pLen).also(inp::readFully).decodeToString()
                            if (u == "bob" && p == "pw123") {
                                sawValidAuth.set(true)
                                out.write(byteArrayOf(1, 0))
                                out.flush()
                            } else {
                                out.write(byteArrayOf(1, 1))
                                out.flush()
                                return@use
                            }
                            inp.readUnsignedByte() // ver
                            inp.readUnsignedByte() // cmd
                            inp.readUnsignedByte() // rsv
                            val atyp = inp.readUnsignedByte()
                            if (atyp == 3) {
                                val dLen = inp.readUnsignedByte()
                                val host = ByteArray(dLen).also(inp::readFully).decodeToString()
                                inp.readFully(ByteArray(2))
                                if (host == "unresolvable.invalid") sawRemoteDomain.set(true)
                            }
                            out.write(byteArrayOf(5, 4, 0, 1, 0, 0, 0, 0, 0, 0))
                            out.flush()
                        }
                    }
                }
            val client =
                createAnkiHttpClient(
                    createPlatformHttpEngine(EffectiveProxy(ProxyMode.Socks5, "127.0.0.1", server.localPort, "bob", "pw123")),
                    requestTimeoutMs = 4_000L,
                    connectTimeoutMs = 4_000L,
                )
            try {
                runCatching { client.get("https://unresolvable.invalid:9443/v1/version") }
                assertTrue(sawValidAuth.get(), "Expected RFC 1929 SOCKS5 auth")
                assertTrue(sawRemoteDomain.get(), "Expected ATYP=0x03 remote domain forwarding")
            } finally {
                stop.set(true)
                runCatching { client.close() }
                runCatching { server.close() }
                t.join(2_000)
            }
        }
}
