package io.github.ankidesk.data

import io.ktor.client.engine.HttpClientEngine
import io.ktor.client.engine.darwin.Darwin
import kotlinx.coroutines.suspendCancellableCoroutine
import platform.Foundation.NSURLSessionConfiguration
import io.github.ankidesk.domain.session.EffectiveProxy
import io.github.ankidesk.domain.session.ProxyFailureException
import kotlin.coroutines.resume

/** Swift-implemented bridge (iOS 18 Network.ProxyConfiguration) registered once at startup. */
interface IosProxyBridge {
    fun configureSession(
        config: NSURLSessionConfiguration,
        mode: String,
        host: String,
        port: Int,
        username: String,
        password: String,
    )

    fun probeTurnTls(
        host: String,
        port: Int,
        mode: String,
        proxyHost: String,
        proxyPort: Int,
        username: String,
        password: String,
        timeoutMs: Int,
        completion: (Boolean, Long, String?) -> Unit,
    )
}

object IosProxyBridgeHolder {
    var bridge: IosProxyBridge? = null
}

internal actual fun createPlatformHttpEngine(proxy: EffectiveProxy): HttpClientEngine =
    Darwin.create {
        configureSession {
            IosProxyBridgeHolder.bridge?.configureSession(
                config = this,
                mode = proxy.mode.wire,
                host = proxy.host,
                port = proxy.port,
                username = proxy.username,
                password = proxy.password,
            )
        }
    }

internal actual suspend fun probeTurnTlsThroughProxy(
    host: String,
    port: Int,
    proxy: EffectiveProxy,
    timeoutMillis: Long,
): Result<Long> {
    val bridge = IosProxyBridgeHolder.bridge ?: return Result.failure(ProxyFailureException("relay-unreachable"))
    return suspendCancellableCoroutine { cont ->
        bridge.probeTurnTls(
            host = host,
            port = port,
            mode = proxy.mode.wire,
            proxyHost = proxy.host,
            proxyPort = proxy.port,
            username = proxy.username,
            password = proxy.password,
            timeoutMs = timeoutMillis.toInt().coerceIn(500, 15_000),
        ) { ok, elapsedMs, err ->
            if (!cont.isActive) return@probeTurnTls
            if (ok) {
                cont.resume(Result.success(elapsedMs))
            } else {
                cont.resume(Result.failure(ProxyFailureException(err ?: "relay-unreachable")))
            }
        }
    }
}
