package io.github.ankidesk.ui.app

import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.rememberUpdatedState
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.launch
import io.github.ankidesk.session.ExchangeContent
import io.github.ankidesk.session.ExchangeKind
import io.github.ankidesk.session.SessionExchange

internal expect val clipboardSupported: Boolean

@Composable
internal expect fun rememberExchangePlatform(): ExchangePlatform

internal interface ExchangePlatform {
    suspend fun readClipboard(kind: ExchangeKind): ExchangeContent?

    suspend fun writeClipboard(content: ExchangeContent): Boolean

    /** Registers a local clipboard change listener and returns an unregister callback. */
    fun observeLocalClipboard(onChanged: () -> Unit): () -> Unit = {}
}

/** Keeps [exchange] synced bidirectionally with the local clipboard while active in foreground. */
@Composable
internal fun AutoClipboardEffect(
    exchange: SessionExchange,
    autoEnabled: Boolean,
    platform: ExchangePlatform = rememberExchangePlatform(),
    foregroundTick: Int = 0,
) {
    val scope = rememberCoroutineScope()
    val enabled by rememberUpdatedState(autoEnabled)
    LaunchedEffect(exchange, autoEnabled) {
        exchange.setAutoSync(autoEnabled)
    }
    val received by exchange.received.collectAsState()
    LaunchedEffect(exchange, received, autoEnabled) {
        val item = received ?: return@LaunchedEffect
        if (!autoEnabled) return@LaunchedEffect
        val written =
            runCatching {
                platform.writeClipboard(ExchangeContent(item.offer.kind, item.bytes))
            }.getOrDefault(false)
        if (written) {
            exchange.recordLocalWrite(item.bytes)
            exchange.consume(item)
        }
    }

    suspend fun pushLocal() {
        if (!enabled) return
        val content =
            runCatching {
                platform.readClipboard(ExchangeKind.Text) ?: platform.readClipboard(ExchangeKind.Png)
            }.getOrNull() ?: return
        if (exchange.shouldSuppressEcho(content.bytes)) return
        try {
            exchange.send(content)
        } catch (e: CancellationException) {
            throw e
        } catch (_: Exception) {
        }
    }

    LaunchedEffect(exchange, autoEnabled, foregroundTick) {
        if (autoEnabled && foregroundTick > 0) pushLocal()
    }

    DisposableEffect(exchange, platform) {
        val unsubscribe =
            platform.observeLocalClipboard {
                if (enabled) scope.launch { pushLocal() }
            }
        onDispose { unsubscribe() }
    }
}

/** Reject unrelated formats and oversized decoded images before handing PNG to the host clipboard. */
internal fun boundedPng(bytes: ByteArray): Boolean {
    val header = byteArrayOf(137.toByte(), 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 73, 72, 68, 82)
    if (bytes.size < 33 || !header.indices.all { bytes[it] == header[it] }) return false

    fun dimension(start: Int): Int = (start..start + 3).fold(0) { value, i -> (value shl 8) or (bytes[i].toInt() and 255) }
    val width = dimension(16)
    val height = dimension(20)
    return width in 1..4096 && height in 1..4096 && width.toLong() * height <= 8_388_608
}
