package io.github.ankidesk.data

import io.ktor.client.HttpClient
import io.ktor.client.engine.HttpClientEngine
import io.ktor.client.plugins.HttpTimeout
import io.ktor.client.plugins.contentnegotiation.ContentNegotiation
import io.ktor.client.plugins.websocket.WebSockets
import io.ktor.serialization.kotlinx.json.json
import kotlinx.serialization.json.Json
import io.github.ankidesk.domain.session.EffectiveProxy

private const val REQUEST_TIMEOUT_MILLIS = 15_000L
private const val CONNECT_TIMEOUT_MILLIS = 10_000L

internal expect fun createPlatformHttpEngine(proxy: EffectiveProxy = EffectiveProxy()): HttpClientEngine

internal expect suspend fun probeTurnTlsThroughProxy(
    host: String,
    port: Int,
    proxy: EffectiveProxy,
    timeoutMillis: Long = 5_000L,
): Result<Long>

internal fun createAnkiHttpClient(
    engine: HttpClientEngine = createPlatformHttpEngine(),
    requestTimeoutMs: Long = REQUEST_TIMEOUT_MILLIS,
    connectTimeoutMs: Long = CONNECT_TIMEOUT_MILLIS,
): HttpClient =
    HttpClient(engine) {
        install(WebSockets)
        install(ContentNegotiation) {
            json(
                Json {
                    ignoreUnknownKeys = true
                    explicitNulls = false
                },
            )
        }
        install(HttpTimeout) {
            requestTimeoutMillis = requestTimeoutMs
            connectTimeoutMillis = connectTimeoutMs
        }
    }
