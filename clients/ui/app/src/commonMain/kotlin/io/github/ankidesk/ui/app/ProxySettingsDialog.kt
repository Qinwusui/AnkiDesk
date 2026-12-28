package io.github.ankidesk.ui.app

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.input.rememberTextFieldState
import androidx.compose.foundation.text.input.setTextAndPlaceCursorAtEnd
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.runtime.snapshotFlow
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.unit.dp
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.launch
import io.github.ankidesk.domain.session.ProxyConfig
import io.github.ankidesk.domain.session.ProxyMode
import io.github.ankidesk.domain.session.ProxyTestResult
import io.github.ankidesk.domain.session.ProxyUriParser
import io.github.ankidesk.ui.designsystem.AnkiButton
import io.github.ankidesk.ui.designsystem.AnkiButtonVariant
import io.github.ankidesk.ui.designsystem.AnkiCard
import io.github.ankidesk.ui.designsystem.AnkiIcon
import io.github.ankidesk.ui.designsystem.AnkiIconButton
import io.github.ankidesk.ui.designsystem.AnkiIconType
import io.github.ankidesk.ui.designsystem.AnkiText
import io.github.ankidesk.ui.designsystem.AnkiTextField
import io.github.ankidesk.ui.designsystem.AnkiTheme

@OptIn(ExperimentalLayoutApi::class)
@Composable
internal fun ProxySettingsDialog(
    graph: AnkiAppGraph,
    isZh: Boolean,
    onDismiss: () -> Unit,
) {
    val state by graph.proxyState.collectAsState()
    val scope = rememberCoroutineScope()

    var draftMode by remember { mutableStateOf(state.saved.mode) }
    val hostField = rememberTextFieldState(state.saved.host)
    val portField = rememberTextFieldState(if (state.saved.port > 0) state.saved.port.toString() else "")
    val userField = rememberTextFieldState(state.saved.username)
    val passField = rememberTextFieldState("")
    var keepSaved by remember { mutableStateOf(state.saved.hasPassword) }
    var localError by remember { mutableStateOf<String?>(null) }
    var confirmingReconnect by remember { mutableStateOf(false) }
    var testedKey by remember { mutableStateOf<String?>(null) }
    var testResult by remember { mutableStateOf<ProxyTestResult?>(null) }
    var splitting by remember { mutableStateOf(false) }

    LaunchedEffect(hostField) {
        snapshotFlow { hostField.text.toString() }.distinctUntilChanged().collect { raw ->
            if (splitting) return@collect
            val trimmed = raw.trim()
            if ("://" in trimmed || (":" in trimmed && trimmed.substringAfterLast(':').toIntOrNull() != null)) {
                val parsed = ProxyUriParser.parse(trimmed, fallbackMode = draftMode)
                if (parsed != null) {
                    splitting = true
                    if ("://" in trimmed) draftMode = parsed.mode
                    hostField.setTextAndPlaceCursorAtEnd(parsed.host)
                    portField.setTextAndPlaceCursorAtEnd(parsed.port.toString())
                    if (parsed.username.isNotEmpty()) userField.setTextAndPlaceCursorAtEnd(parsed.username)
                    if (parsed.password.isNotEmpty()) {
                        passField.setTextAndPlaceCursorAtEnd(parsed.password)
                        keepSaved = false
                    }
                    localError = null
                    splitting = false
                }
            }
        }
    }

    LaunchedEffect(passField) {
        snapshotFlow { passField.text.toString() }.distinctUntilChanged().collect { txt ->
            if (txt.isNotEmpty() && !splitting) keepSaved = false
        }
    }

    val draft =
        ProxyConfig(
            mode = draftMode,
            host = hostField.text.toString().trim(),
            port = portField.text.toString().trim().toIntOrNull() ?: 0,
            username = userField.text.toString(),
            password = passField.text.toString(),
            hasPassword = passField.text.isNotEmpty() || (keepSaved && state.saved.hasPassword),
        )
    val currentKey = draft.draftKey(keepSaved)
    val testPassed = !draftMode.isManual || (testedKey == currentKey && testResult?.controlOk == true)
    val canSave = !state.testing && testPassed

    fun validate(): Boolean {
        if (!ProxyUriParser.validHost(draft.host)) {
            localError = if (isZh) "请输入有效的代理主机地址。" else "Enter a valid proxy host."
            return false
        }
        if (draft.port !in 1..65535) {
            localError = if (isZh) "请输入 1–65535 之间的端口。" else "Enter a port between 1 and 65535."
            return false
        }
        localError = null
        return true
    }

    fun doSave() {
        confirmingReconnect = false
        scope.launch {
            val ok =
                graph.applyProxyConfig(
                    draft = if (draftMode.isManual) draft else ProxyConfig(mode = draftMode),
                    keepSavedPassword = if (draftMode.isManual) keepSaved else false,
                )
            if (ok) {
                onDismiss()
            } else {
                localError = if (isZh) "请先通过信令连通性测试。" else "Pass signaling connectivity test first."
            }
        }
    }

    Box(
        modifier =
            Modifier
                .fillMaxSize()
                .background(Color.Black.copy(alpha = if (AnkiTheme.colors.isDark) 0.72f else 0.44f))
                .clickable(onClick = onDismiss),
        contentAlignment = Alignment.Center,
    ) {
        AnkiCard(
            modifier =
                Modifier
                    .padding(16.dp)
                    .widthIn(max = 480.dp)
                    .fillMaxWidth()
                    .clickable(enabled = false) {},
        ) {
            Column(
                modifier = Modifier.verticalScroll(rememberScrollState()),
                verticalArrangement = Arrangement.spacedBy(12.dp),
            ) {
                Row(
                    Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.SpaceBetween,
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalAlignment = Alignment.CenterVertically) {
                        AnkiIcon(AnkiIconType.Globe, tint = AnkiTheme.colors.primary, size = 18.dp)
                        AnkiText(if (isZh) "代理设置" else "Proxy Settings", style = AnkiTheme.typography.title)
                    }
                    AnkiIconButton(
                        icon = AnkiIconType.Close,
                        contentDescription = if (isZh) "关闭" else "Close",
                        onClick = onDismiss,
                    )
                }

                FlowRow(horizontalArrangement = Arrangement.spacedBy(6.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
                    listOf(
                        ProxyMode.Direct to (if (isZh) "直连" else "Direct"),
                        ProxyMode.System to (if (isZh) "跟随系统" else "System"),
                        ProxyMode.Http to "HTTP",
                        ProxyMode.Socks5 to "SOCKS5",
                    ).forEach { (mode, label) ->
                        AnkiButton(
                            text = label,
                            onClick = {
                                draftMode = mode
                                localError = null
                                confirmingReconnect = false
                            },
                            variant = if (draftMode == mode) AnkiButtonVariant.Primary else AnkiButtonVariant.Secondary,
                        )
                    }
                }

                AnkiText(
                    text =
                        when (draftMode) {
                            ProxyMode.Direct ->
                                if (isZh) "直接连接 AnkiDesk 服务。切回直连保存后，将立即删除已保存的代理密码。"
                                else "Connect directly. Saving deletes any stored proxy password immediately."
                            ProxyMode.System ->
                                if (isZh) "自动跟随系统静态代理及 PAC 脚本。保存后立即删除已保存的代理密码。"
                                else "Follow OS proxy/PAC settings. Saving deletes any stored proxy password immediately."
                            ProxyMode.Http ->
                                if (isZh) "HTTP CONNECT 隧道代理，支持粘贴 http://user:pass@proxy.example:8080 自动拆分。"
                                else "HTTP CONNECT proxy. Paste http://user:pass@proxy.example:8080 to auto-fill."
                            ProxyMode.Socks5 ->
                                if (isZh) "SOCKS5 默认通过代理端远程解析域名（socks5h），支持账密认证。"
                                else "SOCKS5 with remote DNS resolution (socks5h) and optional auth."
                        },
                    color = AnkiTheme.colors.textSecondary,
                )

                if (draftMode.isManual) {
                    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                            AnkiText(if (isZh) "代理主机" else "Host", style = AnkiTheme.typography.label)
                            AnkiTextField(
                                state = hostField,
                                modifier = Modifier.fillMaxWidth(),
                                placeholder = "127.0.0.1",
                                enabled = !state.testing,
                            )
                        }
                        Column(Modifier.widthIn(min = 84.dp, max = 104.dp), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                            AnkiText(if (isZh) "端口" else "Port", style = AnkiTheme.typography.label)
                            AnkiTextField(
                                state = portField,
                                modifier = Modifier.fillMaxWidth(),
                                placeholder = if (draftMode == ProxyMode.Socks5) "1080" else "7890",
                                enabled = !state.testing,
                            )
                        }
                    }

                    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                            AnkiText(if (isZh) "用户名（可选）" else "Username", style = AnkiTheme.typography.label)
                            AnkiTextField(
                                state = userField,
                                modifier = Modifier.fillMaxWidth(),
                                placeholder = if (isZh) "可选" else "Optional",
                                enabled = !state.testing,
                            )
                        }
                        Column(Modifier.weight(1f), verticalArrangement = Arrangement.spacedBy(4.dp)) {
                            AnkiText(if (isZh) "密码（可选）" else "Password", style = AnkiTheme.typography.label)
                            AnkiTextField(
                                state = passField,
                                modifier = Modifier.fillMaxWidth(),
                                placeholder =
                                    if (keepSaved && state.saved.hasPassword) {
                                        if (isZh) "已保存（留空保留）" else "Saved (blank keeps)"
                                    } else {
                                        if (isZh) "可选" else "Optional"
                                    },
                                enabled = !state.testing,
                                isPassword = true,
                            )
                        }
                    }

                    val boxShape = RoundedCornerShape(10.dp)
                    Column(
                        modifier =
                            Modifier
                                .fillMaxWidth()
                                .clip(boxShape)
                                .background(AnkiTheme.colors.surfaceInput)
                                .border(1.dp, AnkiTheme.colors.border, boxShape)
                                .padding(12.dp),
                        verticalArrangement = Arrangement.spacedBy(6.dp),
                    ) {
                        val activeResult = if (testedKey == currentKey) testResult else null
                        AnkiText(
                            text =
                                when {
                                    state.testing -> if (isZh) "信令服务：测试中…" else "Signaling: testing…"
                                    activeResult == null -> if (isZh) "信令服务：待测试（通过后可保存）" else "Signaling: untested"
                                    activeResult.controlOk ->
                                        if (isZh) "信令服务：✓ 通过 · ${activeResult.controlMs} ms"
                                        else "Signaling: ✓ OK · ${activeResult.controlMs} ms"
                                    else ->
                                        if (isZh) "信令服务：✗ ${proxyErrorText(activeResult.controlError, true)}"
                                        else "Signaling: ✗ ${proxyErrorText(activeResult.controlError, false)}"
                                },
                            color =
                                when {
                                    activeResult?.controlOk == true -> AnkiTheme.colors.success
                                    activeResult != null -> AnkiTheme.colors.danger
                                    else -> AnkiTheme.colors.textSecondary
                                },
                        )
                        AnkiText(
                            text =
                                when {
                                    state.testing -> if (isZh) "中继隧道：测试中…" else "Relay: testing…"
                                    activeResult == null -> if (isZh) "中继隧道：待测试" else "Relay: untested"
                                    activeResult.relayOk ->
                                        if (isZh) "中继隧道：✓ 通过 · ${activeResult.relayMs} ms"
                                        else "Relay: ✓ OK · ${activeResult.relayMs} ms"
                                    else ->
                                        if (isZh) "中继隧道：⚠ ${proxyErrorText(activeResult.relayError, true)}"
                                        else "Relay: ⚠ ${proxyErrorText(activeResult.relayError, false)}"
                                },
                            color =
                                when {
                                    activeResult?.relayOk == true -> AnkiTheme.colors.success
                                    activeResult != null -> AnkiTheme.colors.warning
                                    else -> AnkiTheme.colors.textSecondary
                                },
                        )
                    }
                }

                localError?.let { AnkiText(it, color = AnkiTheme.colors.danger) }

                if (confirmingReconnect) {
                    AnkiText(
                        if (isZh) "修改代理将断开当前远程会话并按新配置重新连接，确认继续？"
                        else "Saving disconnects active sessions and reconnects via the new proxy. Continue?",
                        color = AnkiTheme.colors.danger,
                    )
                }

                Row(
                    Modifier.fillMaxWidth(),
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    if (draftMode.isManual) {
                        AnkiButton(
                            text = if (state.testing) (if (isZh) "测试中…" else "Testing…") else (if (isZh) "测试连接" else "Test"),
                            onClick = {
                                if (!validate()) return@AnkiButton
                                confirmingReconnect = false
                                val k = currentKey
                                scope.launch {
                                    val r = graph.testProxy(draft, keepSaved)
                                    testedKey = k
                                    testResult = r
                                }
                            },
                            enabled = !state.testing,
                            variant = AnkiButtonVariant.Secondary,
                        )
                    }
                    Box(Modifier.weight(1f))
                    AnkiButton(
                        text = if (isZh) "取消" else "Cancel",
                        onClick = onDismiss,
                        variant = AnkiButtonVariant.Secondary,
                    )
                    AnkiButton(
                        text =
                            if (confirmingReconnect) {
                                if (isZh) "确认保存" else "Confirm"
                            } else {
                                if (isZh) "保存" else "Save"
                            },
                        onClick = {
                            if (draftMode.isManual && !validate()) return@AnkiButton
                            if (!confirmingReconnect && graph.hasActiveProxyWork()) {
                                confirmingReconnect = true
                                return@AnkiButton
                            }
                            doSave()
                        },
                        enabled = canSave,
                        variant = AnkiButtonVariant.Primary,
                    )
                }
            }
        }
    }
}

private fun proxyErrorText(code: String?, isZh: Boolean): String =
    when (code) {
        "proxy-auth-failed" -> if (isZh) "代理认证失败" else "Proxy authentication failed"
        "proxy-unreachable" -> if (isZh) "无法连接代理" else "Proxy unreachable"
        "proxy-timeout" -> if (isZh) "连接代理超时" else "Proxy timeout"
        "server-unreachable" -> if (isZh) "代理已连通但服务不可达" else "Service unreachable via proxy"
        "relay-timeout" -> if (isZh) "中继超时（媒体可能受限）" else "Relay timeout (media may be limited)"
        "relay-unreachable" -> if (isZh) "中继不可达（媒体可能受限）" else "Relay unreachable (media may be limited)"
        "invalid-proxy" -> if (isZh) "参数格式无效" else "Invalid proxy settings"
        else -> code ?: if (isZh) "连接失败" else "Failed"
    }
