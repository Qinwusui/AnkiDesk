package io.github.ankidesk.ui.app

import androidx.compose.foundation.border
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.Composable
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.launch
import io.github.ankidesk.session.ExchangeContent
import io.github.ankidesk.session.ExchangeKind
import io.github.ankidesk.session.ExchangeResult
import io.github.ankidesk.session.SessionExchange
import io.github.ankidesk.ui.designsystem.AnkiButton
import io.github.ankidesk.ui.designsystem.AnkiButtonVariant
import io.github.ankidesk.ui.designsystem.AnkiCard
import io.github.ankidesk.ui.designsystem.AnkiIconType
import io.github.ankidesk.ui.designsystem.AnkiText
import io.github.ankidesk.ui.designsystem.AnkiTheme

@Composable
internal fun ExchangePanel(
    exchange: SessionExchange,
    zh: Boolean,
    modifier: Modifier,
    visible: Boolean = false,
    onDismiss: (() -> Unit)? = null,
) {
    val platform = rememberExchangePlatform()
    val scope = rememberCoroutineScope()
    val pending by exchange.pending.collectAsState()
    val received by exchange.received.collectAsState()
    val busy by exchange.busy.collectAsState()
    var open by remember(exchange) { mutableStateOf(false) }
    var working by remember(exchange) { mutableStateOf(false) }
    var notice by remember(exchange) { mutableStateOf("") }

    fun label(cn: String, en: String): String = if (zh) cn else en
    val failed = label("操作失败，请检查剪贴板。", "Action failed. Check the clipboard.")

    fun runAction(action: suspend () -> Unit) {
        if (working) return
        working = true
        notice = ""
        scope.launch {
            try {
                action()
            } catch (e: CancellationException) {
                throw e
            } catch (_: Exception) {
                notice = failed
            } finally {
                working = false
            }
        }
    }

    fun send(provide: suspend () -> ExchangeContent?) =
        runAction {
            val content = provide()
            if (content == null) {
                notice = label("没有可发送的剪贴板内容。", "No matching clipboard content.")
            } else {
                notice =
                    when (exchange.send(content)) {
                        ExchangeResult.Delivered -> label("对方已收到。", "The peer received the data.")
                        ExchangeResult.Declined -> label("对方未接收。", "The offer was declined.")
                        ExchangeResult.Failed -> failed
                        ExchangeResult.Busy -> label("已有传输在进行。", "Another transfer is in progress.")
                    }
            }
        }

    val title = label("会话剪贴板", "Session clipboard")
    val alert = pending != null || received != null

    fun close() {
        open = false
        onDismiss?.invoke()
    }
    if (onDismiss == null) {
        AnkiButton(
            if (alert) "$title •" else title,
            { open = true },
            modifier.heightIn(min = 48.dp),
            variant = AnkiButtonVariant.Secondary,
            icon = AnkiIconType.Clipboard,
        )
    }
    if (open || visible) {
        Dialog(onDismissRequest = ::close) {
            AnkiCard(Modifier.widthIn(max = 460.dp).border(1.dp, AnkiTheme.colors.borderStrong, RoundedCornerShape(AnkiTheme.dimens.radius))) {
                Column(Modifier.verticalScroll(rememberScrollState()).padding(12.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    AnkiText(title, style = AnkiTheme.typography.title)
                    AnkiText(
                        label("仅发送你选择的内容，接收需对方确认。", "Only selected items are sent. The other device must accept."),
                        color = AnkiTheme.colors.textSecondary,
                    )
                    if (notice.isNotEmpty()) AnkiText(notice)
                    if (busy) AnkiText(label("正在发送或等待对方确认…", "Sending or waiting for confirmation…"))
                    pending?.let { offer ->
                        val name =
                            when (offer.kind) {
                                ExchangeKind.Text -> label("剪贴板文本", "Clipboard text")
                                ExchangeKind.Png -> label("剪贴板 PNG", "Clipboard PNG")
                            }
                        AnkiText("$name · ${offer.bytes} B")
                        AnkiButton(label("接收", "Accept"), {
                            // Incoming actions stay usable while an outgoing offer is waiting for the peer.
                            scope.launch {
                                try {
                                    if (!exchange.respond(offer, true)) notice = failed
                                } catch (e: CancellationException) {
                                    throw e
                                } catch (_: Exception) {
                                    notice = failed
                                }
                            }
                        })
                        AnkiButton(label("拒绝", "Decline"), { scope.launch { exchange.respond(offer, false) } })
                    }
                    received?.let { item ->
                        AnkiButton(label("复制到本机剪贴板", "Copy to local clipboard"), {
                            scope.launch {
                                try {
                                    val completed = platform.writeClipboard(ExchangeContent(item.offer.kind, item.bytes))
                                    if (completed) {
                                        exchange.consume(item)
                                        notice = label("已复制。", "Copied.")
                                    } else {
                                        notice = failed
                                    }
                                } catch (e: CancellationException) {
                                    throw e
                                } catch (_: Exception) {
                                    notice = failed
                                }
                            }
                        })
                        AnkiButton(label("丢弃", "Discard"), { exchange.consume(item) })
                    }
                    AnkiButton(
                        label("发送剪贴板文本", "Send clipboard text"),
                        { send { platform.readClipboard(ExchangeKind.Text) } },
                        enabled = !working,
                    )
                    AnkiButton(
                        label("发送剪贴板 PNG", "Send clipboard PNG"),
                        { send { platform.readClipboard(ExchangeKind.Png) } },
                        enabled = !working,
                    )
                    AnkiButton(label("关闭", "Close"), ::close, variant = AnkiButtonVariant.Secondary)
                }
            }
        }
    }
}
