// Mobile unit-test host only. Desktop entry points live in native/.
package io.github.ankidesk.ui.app

import androidx.compose.runtime.Composable
import io.github.ankidesk.session.ExchangeContent
import io.github.ankidesk.session.ExchangeKind

internal actual val clipboardSupported: Boolean = false

@Composable
internal actual fun rememberExchangePlatform(): ExchangePlatform = UnsupportedExchange

private object UnsupportedExchange : ExchangePlatform {
    override suspend fun readClipboard(kind: ExchangeKind): ExchangeContent? = null

    override suspend fun writeClipboard(content: ExchangeContent): Boolean = false
}
