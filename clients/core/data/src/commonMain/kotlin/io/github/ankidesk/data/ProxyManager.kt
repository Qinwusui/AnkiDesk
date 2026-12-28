package io.github.ankidesk.data

import io.ktor.client.HttpClient
import io.ktor.client.engine.HttpClientEngine
import io.ktor.client.request.get
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharedFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asSharedFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import io.github.ankidesk.domain.session.EffectiveProxy
import io.github.ankidesk.domain.session.ProxyConfig
import io.github.ankidesk.domain.session.ProxyFailureException
import io.github.ankidesk.domain.session.ProxyMode
import io.github.ankidesk.domain.session.ProxyRuntimeState
import io.github.ankidesk.domain.session.ProxyTestResult
import io.github.ankidesk.domain.session.ProxyUriParser
import kotlin.time.TimeSource

/**
 * Owns live proxy configuration, hot-swappable Ktor [HttpClient], dual-layer probe
 * gating, and non-blocking runtime auto-fallback to direct connections.
 */
class ProxyManager(
    private val store: ProxyStore,
    private val engineFactory: (EffectiveProxy) -> HttpClientEngine = ::createPlatformHttpEngine,
    private val relayProbe: suspend (String, Int, EffectiveProxy, Long) -> Result<Long> = ::probeTurnTlsThroughProxy,
) {
    private val initialConfig = runCatching { store.load() }.getOrDefault(ProxyConfig())
    private val stateFlow = MutableStateFlow(ProxyRuntimeState(saved = initialConfig.redacted()))
    val state: StateFlow<ProxyRuntimeState> = stateFlow.asStateFlow()

    private val reconfigureFlow = MutableSharedFlow<Unit>(extraBufferCapacity = 4)
    val reconfigureEvents: SharedFlow<Unit> = reconfigureFlow.asSharedFlow()

    private var activeConfig: ProxyConfig = initialConfig

    @kotlin.concurrent.Volatile
    private var activeClient: HttpClient = createAnkiHttpClient(engineFactory(toEffective(initialConfig, degraded = false)))

    val currentHttpClient: HttpClient get() = activeClient

    fun effectiveProxy(): EffectiveProxy = toEffective(activeConfig, stateFlow.value.degraded)

    fun savedPasswordAvailable(): Boolean = activeConfig.hasPassword && activeConfig.password.isNotEmpty()

    private fun hydrateDraft(draft: ProxyConfig, keepSavedPassword: Boolean): ProxyConfig {
        if (!draft.mode.isManual) return ProxyConfig(mode = draft.mode)
        val pass =
            when {
                draft.password.isNotEmpty() -> draft.password
                keepSavedPassword && activeConfig.hasPassword -> activeConfig.password
                else -> ""
            }
        return draft.copy(host = draft.host.trim(), password = pass, hasPassword = pass.isNotEmpty())
    }

    suspend fun testConnection(draft: ProxyConfig, keepSavedPassword: Boolean, serverUrl: String): ProxyTestResult {
        val candidate = hydrateDraft(draft, keepSavedPassword)
        if (candidate.mode.isManual &&
            (!ProxyUriParser.validHost(candidate.host) || candidate.port !in 1..65535 || !ProxyUriParser.validCred(candidate.username) || !ProxyUriParser.validCred(candidate.password))
        ) {
            val bad = ProxyTestResult(controlOk = false, controlError = "invalid-proxy", relayOk = false, relayError = "invalid-proxy")
            stateFlow.update { it.copy(testing = false, testSeq = it.testSeq + 1, lastTestResult = bad, lastTestKey = null) }
            return bad
        }
        val key = draft.draftKey(keepSavedPassword)
        stateFlow.update { it.copy(testing = true) }
        val eff = toEffective(candidate, degraded = false)
        val probeClient = createAnkiHttpClient(engineFactory(eff), requestTimeoutMs = 6_000L, connectTimeoutMs = 6_000L)
        var controlOk = false
        var controlMs = 0
        var controlError: String? = null
        try {
            val mark = TimeSource.Monotonic.markNow()
            val resp = probeClient.get("${serverUrl.trim().trimEnd('/')}/v1/version")
            controlMs = mark.elapsedNow().inWholeMilliseconds.toInt()
            if (resp.status.value in 200..299) {
                controlOk = true
            } else if (resp.status.value == 407) {
                controlError = "proxy-auth-failed"
            } else {
                controlError = "server-unreachable"
            }
        } catch (e: CancellationException) {
            throw e
        } catch (e: Exception) {
            controlError = classifyProxyException(e, eff) ?: "server-unreachable"
        } finally {
            probeClient.close()
        }

        val relayResult = relayProbe("turn.cloudflare.com", 443, eff, 5_000L)
        val result =
            if (relayResult.isSuccess) {
                ProxyTestResult(
                    controlOk = controlOk,
                    controlMs = controlMs,
                    controlError = controlError,
                    relayOk = true,
                    relayMs = relayResult.getOrDefault(0L).toInt(),
                )
            } else {
                val err = relayResult.exceptionOrNull()
                ProxyTestResult(
                    controlOk = controlOk,
                    controlMs = controlMs,
                    controlError = controlError,
                    relayOk = false,
                    relayError = err?.let { classifyProxyException(it, eff) } ?: "relay-unreachable",
                )
            }
        stateFlow.update {
            it.copy(
                testing = false,
                testSeq = it.testSeq + 1,
                lastTestResult = result,
                lastTestKey = key,
            )
        }
        return result
    }

    fun canApply(draft: ProxyConfig, keepSavedPassword: Boolean): Boolean {
        if (!draft.mode.isManual) return true
        val current = stateFlow.value
        val key = draft.draftKey(keepSavedPassword)
        val tested = current.lastTestResult
        return tested != null && tested.controlOk && current.lastTestKey == key
    }

    /** Applies [draft] after enforcing the dual-layer controlOk gate for manual modes. */
    fun applyConfig(draft: ProxyConfig, keepSavedPassword: Boolean): Boolean {
        if (!canApply(draft, keepSavedPassword)) return false
        val persisted = store.save(draft, keepSavedPassword)
        activeConfig = persisted
        swapEngine(toEffective(persisted, degraded = false))
        stateFlow.update {
            it.copy(
                saved = persisted.redacted(),
                degraded = false,
                degradedReason = null,
                lastTestKey = null,
            )
        }
        reconfigureFlow.tryEmit(Unit)
        return true
    }

    /** Automatically falls back to direct without deleting saved credentials. */
    fun reportRuntimeFailure(reason: String) {
        if (activeConfig.mode == ProxyMode.Direct || stateFlow.value.degraded) return
        stateFlow.update { it.copy(degraded = true, degradedReason = reason) }
        swapEngine(EffectiveProxy())
        reconfigureFlow.tryEmit(Unit)
    }

    suspend fun retry(serverUrl: String): ProxyTestResult {
        val saved = activeConfig
        val result = testConnection(saved.redacted(), keepSavedPassword = true, serverUrl = serverUrl)
        if (result.controlOk && stateFlow.value.degraded) {
            swapEngine(toEffective(activeConfig, degraded = false))
            stateFlow.update { it.copy(degraded = false, degradedReason = null) }
            reconfigureFlow.tryEmit(Unit)
        }
        return result
    }

    fun close() {
        activeClient.close()
    }

    private fun swapEngine(effective: EffectiveProxy) {
        val old = activeClient
        activeClient = createAnkiHttpClient(engineFactory(effective))
        runCatching { old.close() }
    }

    private fun toEffective(cfg: ProxyConfig, degraded: Boolean): EffectiveProxy =
        if (degraded || cfg.mode == ProxyMode.Direct) {
            EffectiveProxy(mode = ProxyMode.Direct)
        } else if (cfg.mode == ProxyMode.System) {
            EffectiveProxy(mode = ProxyMode.System)
        } else {
            EffectiveProxy(cfg.mode, cfg.host, cfg.port, cfg.username, cfg.password)
        }
}

fun classifyProxyException(e: Throwable, proxy: EffectiveProxy): String? {
    if (!proxy.isManualActive) return null
    if (e is ProxyFailureException) return e.reason
    val cause = e.cause
    if (cause is ProxyFailureException) return cause.reason
    val msg = (e.message.orEmpty() + " " + cause?.message.orEmpty()).lowercase()
    return when {
        "407" in msg || "proxy authentication" in msg || "authenticate with proxy" in msg || "proxy-auth" in msg -> "proxy-auth-failed"
        "socks5" in msg && ("auth" in msg || "rejected" in msg || "password" in msg) -> "proxy-auth-failed"
        "timed out" in msg || "timeout" in msg -> "proxy-timeout"
        "connection refused" in msg || "failed to connect" in msg || "unreachable" in msg || "unknownhost" in msg -> "proxy-unreachable"
        else -> null
    }
}
