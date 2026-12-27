package io.github.ankidesk.ui.app

import androidx.compose.runtime.Composable
import platform.Foundation.NSNotificationCenter
import platform.Foundation.NSOperationQueue
import platform.UIKit.*
import io.github.ankidesk.session.ExchangeContent
import io.github.ankidesk.session.ExchangeKind

internal actual val clipboardSupported = true

@Composable
internal actual fun rememberExchangePlatform(): ExchangePlatform = AppleClipboard

private object AppleClipboard : ExchangePlatform {
    private val active get() = UIApplication.sharedApplication.applicationState == UIApplicationState.UIApplicationStateActive
    private val board get() = UIPasteboard.generalPasteboard
    private var lastWrite = -1L

    override suspend fun readClipboard(kind: ExchangeKind): ExchangeContent? {
        if (!active) return null
        val bytes = when (kind) {
            ExchangeKind.Text -> board.string?.encodeToByteArray()
            ExchangeKind.Png -> board.dataForPasteboardType("public.png")?.takeIf { it.length <= kind.maxBytes.toULong() }
                ?.array()?.takeIf(::boundedPng)
        } ?: return null
        return ExchangeContent(kind, bytes).takeIf { bytes.size in 1..kind.maxBytes }
    }

    override suspend fun writeClipboard(content: ExchangeContent): Boolean {
        if (!active || content.bytes.size !in 1..content.kind.maxBytes) return false
        when (content.kind) {
            ExchangeKind.Text -> board.string = content.bytes.decodeToString(throwOnInvalidSequence = true)
            ExchangeKind.Png -> {
                if (!boundedPng(content.bytes)) return false
                board.setData(content.bytes.data(), forPasteboardType = "public.png")
            }
        }
        lastWrite = board.changeCount
        return true
    }

    override fun observeLocalClipboard(onChanged: () -> Unit): () -> Unit {
        val center = NSNotificationCenter.defaultCenter
        val token = center.addObserverForName(UIPasteboardChangedNotification, board, NSOperationQueue.mainQueue) {
            if (active && board.changeCount != lastWrite) onChanged()
        }
        return { center.removeObserver(token) }
    }
}
