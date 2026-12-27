package io.github.ankidesk.ui.app

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.input.TextFieldState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.input.key.Key
import androidx.compose.ui.input.key.KeyEvent
import androidx.compose.ui.input.key.KeyEventType
import androidx.compose.ui.input.key.isCtrlPressed
import androidx.compose.ui.input.key.isMetaPressed
import androidx.compose.ui.input.key.key
import androidx.compose.ui.input.key.onPreviewKeyEvent
import androidx.compose.ui.input.key.type
import androidx.compose.ui.semantics.ProgressBarRangeInfo
import androidx.compose.ui.semantics.progressBarRangeInfo
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import io.github.ankidesk.domain.device.Device
import io.github.ankidesk.domain.device.DevicePlatform
import io.github.ankidesk.ui.designsystem.AnkiButton
import io.github.ankidesk.ui.designsystem.AnkiButtonVariant
import io.github.ankidesk.ui.designsystem.AnkiCard
import io.github.ankidesk.ui.designsystem.AnkiIconButton
import io.github.ankidesk.ui.designsystem.AnkiIconType
import io.github.ankidesk.ui.designsystem.AnkiSwitch
import io.github.ankidesk.ui.designsystem.AnkiText
import io.github.ankidesk.ui.designsystem.AnkiTextField
import io.github.ankidesk.ui.designsystem.AnkiTheme

internal class FilePanelState(val center: TransferCenter) {
    var visible by mutableStateOf(false)
    var selected by mutableStateOf<String?>(null)
    var connectCode by mutableStateOf<String?>(null)
    var draft by mutableStateOf(emptyList<String>())
    var paste by mutableStateOf(false)
    var notice by mutableStateOf(false)
    var choosing by mutableStateOf<String?>(null)
    var folder by mutableStateOf("")
    lateinit var tools: TransferTools

    fun show(id: String?, connectCode: String? = null) {
        if (id != null || draft.isEmpty()) selected = id
        this.connectCode = connectCode?.takeIf(String::isNotBlank)
        visible = true
    }

    fun add(refs: List<String>, fromClipboard: Boolean) {
        draft = (draft + refs).distinct()
        paste = paste || fromClipboard
        visible = true
        notice = false
    }

    fun clear() {
        draft = emptyList()
        paste = false
    }

    fun key(event: KeyEvent, peer: String?): Boolean {
        if (event.type != KeyEventType.KeyDown || event.key != Key.V || !(event.isCtrlPressed || event.isMetaPressed)) return false
        if (!tools.pasteFiles()) return false
        if (peer != null) selected = peer
        return true
    }
}

@Composable
internal fun rememberFilePanel(center: TransferCenter?): FilePanelState? {
    if (center == null) return null
    val state = remember(center) { FilePanelState(center) }
    DisposableEffect(state) { onDispose { center.discardDraft(state.draft) } }
    state.tools = transferTools(state::add) { state.folder = it }
    return state
}

@Composable
internal fun FileTransferPanel(graph: AnkiAppGraph, panel: FilePanelState, localId: String?, zh: Boolean) {
    val center = panel.center
    val board by center.board.collectAsState()
    val request =
        board.tasks.firstOrNull { it.phase == TransferPhase.ReceivingOffer || it.phase == TransferPhase.ConfirmTarget }
            ?: board.tasks.firstOrNull { it.phase == TransferPhase.Mobile }
    LaunchedEffect(request?.id, request?.phase) {
        if (request != null) {
            panel.visible = true
            panel.choosing = request.id
            panel.folder = ""
        }
    }
    if (!panel.visible) return
    val devices by remember(graph) { graph.observeDevices() }.collectAsState(initial = emptyList())
    val peers =
        devices.filter {
            it.id != localId && it.platform in setOf(DevicePlatform.MacOs, DevicePlatform.Windows, DevicePlatform.Android, DevicePlatform.Ios)
        }
    val selected = peers.firstOrNull { it.id == panel.selected }
    var settings by remember { mutableStateOf(false) }

    fun label(c: String, e: String) = if (zh) c else e
    Dialog(onDismissRequest = { panel.visible = false }) {
        AnkiCard(
            Modifier
                .widthIn(max = 640.dp)
                .fillMaxWidth()
                .border(1.dp, AnkiTheme.colors.borderStrong, RoundedCornerShape(AnkiTheme.dimens.radius))
                .onPreviewKeyEvent { panel.key(it, null) }
                .fileDrop(panel::add),
        ) {
            Column(Modifier.fillMaxWidth(), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    AnkiText(label("文件传输", "Files"), Modifier.weight(1f), style = AnkiTheme.typography.title)
                    AnkiIconButton(
                        icon = if (settings) AnkiIconType.Back else AnkiIconType.Settings,
                        contentDescription = if (settings) label("返回", "Back") else label("设置", "Settings"),
                        onClick = { settings = !settings },
                    )
                    AnkiIconButton(
                        icon = AnkiIconType.Close,
                        contentDescription = label("收起", "Hide"),
                        onClick = { panel.visible = false },
                    )
                }
                LazyColumn(Modifier.fillMaxWidth().weight(1f, fill = false), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                    if (request != null) {
                        item(key = "prompt-" + request.id) {
                            FileTaskRow(panel, request, peers, zh)
                        }
                    }
                    if (settings) {
                        item { TransferSettings(panel, board, peers, zh) }
                    } else {
                        item {
                            Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                                AnkiText(label("发送到", "Send to"), style = AnkiTheme.typography.label)
                                if (peers.isEmpty()) AnkiText(label("请在另一台设备登录同一账号。", "Sign in to this account on another device."))
                                Row(Modifier.horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                                    peers.sortedByDescending { it.online }.forEach { peer ->
                                        val title = peer.name + if (peer.online) "" else label(" · 离线", " · Offline")
                                        AnkiButton(
                                            title,
                                            { panel.selected = peer.id },
                                            variant =
                                                if (selected ==
                                                    peer
                                                ) {
                                                    AnkiButtonVariant.Primary
                                                } else {
                                                    AnkiButtonVariant.Secondary
                                                },
                                        )
                                    }
                                }
                                Row(Modifier.horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                                    SmallButton(label("选择文件", "Files"), panel.tools.pickFiles)
                                    SmallButton(label("文件夹", "Folder"), panel.tools.pickTree)
                                    SmallButton(label("粘贴文件", "Paste files")) { panel.notice = !panel.tools.pasteFiles() }
                                }
                                if (panel.notice) {
                                    AnkiText(
                                        label("剪贴板里没有可读取的文件。", "No readable files in clipboard."),
                                        color = AnkiTheme.colors.danger,
                                    )
                                }
                                if (panel.draft.isNotEmpty()) {
                                    AnkiText(
                                        panel.draft
                                            .take(
                                                3,
                                            ).joinToString(" · ") { it.substringAfterLast('/').substringAfterLast('\\').takeLast(68) },
                                    )
                                    Row(
                                        verticalAlignment = Alignment.CenterVertically,
                                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                                    ) {
                                        val codeTarget = panel.connectCode?.takeIf { selected == null && it.isNotBlank() }
                                        AnkiButton(label("发送 ${panel.draft.size} 项", "Send ${panel.draft.size}"), {
                                            when {
                                                selected != null -> {
                                                    center.queue(selected.id, panel.draft, panel.paste)
                                                    panel.clear()
                                                }

                                                codeTarget != null -> {
                                                    center.queueByCode(codeTarget, panel.draft)
                                                    panel.clear()
                                                }
                                            }
                                        }, Modifier.weight(1f), enabled = selected != null || codeTarget != null)
                                        SmallButton(label("清空", "Clear")) { center.discardDraft(panel.draft); panel.clear() }
                                    }
                                }
                                AnkiText(
                                    label("优先直连 · 同名保留两份 · 逐个传输", "Direct first · Keep both copies · One task at a time"),
                                    color = AnkiTheme.colors.textSecondary,
                                )
                            }
                        }
                        items(
                            board.tasks.filterNot { it.id == request?.id }.sortedBy { it.finished },
                            key = { it.id },
                        ) { FileTaskRow(panel, it, peers, zh) }
                    }
                }
            }
        }
    }
}

@Composable
private fun SmallButton(name: String, call: () -> Unit) = AnkiButton(name, call, variant = AnkiButtonVariant.Secondary)

@Composable
private fun TransferSettings(panel: FilePanelState, board: TransferBoard, peers: List<Device>, zh: Boolean) {
    val center = panel.center

    fun label(a: String, b: String) = if (zh) a else b
    Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
        AnkiText(label("带宽 · 远控优先", "Bandwidth · Prioritize remote control"), style = AnkiTheme.typography.label)
        RateEditor(label("上传", "Upload"), board.upload, zh) { center.limit(null, it, true) }
        RateEditor(label("下载", "Download"), board.download, zh) { center.limit(null, it, false) }
        panel.tools.enableNotifications?.let { notifications ->
            TransferSwitch(label("始终允许使用移动数据", "Always allow mobile data"), board.alwaysMobile, center::allowMobile)
            SmallButton(label("允许传输进度通知", "Enable progress notifications"), notifications)
        }
        AnkiText(label("自动接收 · 每台设备单独授权", "Automatic inbox · Per device"), style = AnkiTheme.typography.label)
        if (board.trusted.isEmpty()) AnkiText(label("暂无可信设备。接收文件时可设置。", "No trusted senders. Set up trust when receiving files."))
        board.trusted.forEach { (id, trust) ->
            AnkiText((peers.find { it.id == id }?.name ?: id.take(8)) + " · " + humanBytes(trust.quota) + label(" / 天", " / day"))
            AnkiText(trust.folder, color = AnkiTheme.colors.textSecondary)
            SmallButton(label("撤销自动接收", "Revoke automatic receipt")) { center.revoke(id) }
        }
        AnkiText(
            label("预留 2 GiB 空间。断点保留 7 天，重启后手动继续。", "2 GiB reserved. Partial transfers expire after 7 days. Resume manually after restart."),
            color = AnkiTheme.colors.textSecondary,
        )
    }
}

@Composable
private fun TransferSwitch(text: String, on: Boolean, set: (Boolean) -> Unit) {
    Row(verticalAlignment = Alignment.CenterVertically) {
        AnkiText(text, Modifier.weight(1f))
        AnkiSwitch(on, set, text)
    }
}

@Composable
private fun RateEditor(name: String, value: Long, zh: Boolean, save: (Long) -> Unit) {
    val field = remember(value) { TextFieldState((value / 1024).toString()) }
    val rate =
        field.text
            .toString()
            .toLongOrNull()
            ?.takeIf { it in 0..1_048_576_000L }
    Row(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalAlignment = Alignment.CenterVertically) {
        AnkiText(name, Modifier.weight(1f))
        AnkiTextField(field, Modifier.weight(1.1f), accessibilityLabel = "$name KiB/s")
        AnkiButton(if (zh) "应用" else "Set", { rate?.let { save(it * 1024) } }, enabled = rate != null)
    }
    AnkiText(if (zh) "KiB/s，0 表示不限速" else "KiB/s · 0 = unlimited", color = AnkiTheme.colors.textSecondary)
}

@Composable
private fun FileTaskRow(panel: FilePanelState, task: FileTask, peers: List<Device>, zh: Boolean) {
    val phase = task.phase
    val center = panel.center
    var limits by remember(task.id) { mutableStateOf(false) }
    val label = { c: String, e: String -> if (zh) c else e }
    val peer = peers.firstOrNull { it.id == task.peer }?.name ?: task.peer.take(8)
    val ratio =
        if (phase == TransferPhase.Complete) {
            1f
        } else {
            (
                task.bytes.toDouble() /
                    task.total.coerceAtLeast(
                        1,
                    )
            ).toFloat().coerceIn(0f, 1f)
        }
    val title = if (task.outgoing) "↑ $peer" else "↓ $peer"
    val remaining = if (task.speed > 0) " · ${((task.total - task.bytes).coerceAtLeast(0) / task.speed)} s" else ""
    val taskShape = RoundedCornerShape(12.dp)
    Column(
        Modifier
            .fillMaxWidth()
            .background(AnkiTheme.colors.surfaceInput, taskShape)
            .border(1.dp, AnkiTheme.colors.border, taskShape)
            .padding(12.dp),
        verticalArrangement = Arrangement.spacedBy(8.dp),
    ) {
        AnkiText("$title · ${task.name.ifEmpty{label("准备中","Preparing")}}", style = AnkiTheme.typography.label)
        AnkiText(
            listOf(phaseText(phase, zh), "${task.index}/${task.entries}", "${(ratio * 100).toInt()}%")
                .filter {
                    it.isNotEmpty()
                }.joinToString(" · "),
            color = AnkiTheme.colors.primary,
        )
        Box(
            Modifier.fillMaxWidth().height(5.dp).background(AnkiTheme.colors.border).semantics {
                progressBarRangeInfo =
                    ProgressBarRangeInfo(ratio, 0f..1f)
            },
        ) {
            Box(Modifier.fillMaxWidth(ratio).height(5.dp).background(AnkiTheme.colors.primary))
        }
        val speed = if (task.speed > 0) " · ${humanBytes(task.speed)}/s$remaining" else ""
        AnkiText("${humanBytes(task.bytes)} / ${humanBytes(task.total)}$speed", color = AnkiTheme.colors.textSecondary)
        if (task.current.isNotEmpty() && !task.finished) AnkiText(task.current)
        if (task.error.isNotEmpty()) AnkiText(errorText(task.error, zh), color = AnkiTheme.colors.textSecondary)
        if (phase == TransferPhase.ReceivingOffer) ReceivePrompt(panel, task, zh)
        if (phase == TransferPhase.ConfirmTarget) {
            AnkiText(label("对方选择保存到：", "Save on peer: ") + task.targetLabel)
            AnkiButton(label("确认发送", "Confirm destination"), { center.act(task.id, TransferAction.Confirm) })
        }
        if (phase == TransferPhase.Complete && task.lastSaved.isNotEmpty()) AnkiText(task.lastSaved, color = AnkiTheme.colors.textSecondary)
        Row(Modifier.horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(6.dp)) {
            when {
                task.finished -> {
                    if (task.lastSaved.isNotEmpty() && phase == TransferPhase.Complete) {
                        SmallButton(label("打开位置", "Open")) { panel.tools.reveal(task.lastSaved) }
                        SmallButton(label("复制文件", "Copy file")) { panel.tools.copyReceived(task.lastSaved) }
                    }
                    SmallButton(label("移除记录", "Remove")) { center.act(task.id, TransferAction.Remove) }
                }

                else -> {
                    when (phase) {
                        TransferPhase.Paused, TransferPhase.Failed, TransferPhase.Interrupted -> {
                            SmallButton(
                                if (phase ==
                                    TransferPhase.Failed
                                ) {
                                    label("重试", "Retry")
                                } else {
                                    label("继续", "Resume")
                                },
                            ) { center.act(task.id, TransferAction.Continue) }
                            if (task.outgoing && phase != TransferPhase.Interrupted && panel.draft.isNotEmpty() &&
                                panel.selected == task.peer
                            ) {
                                SmallButton(label("重新关联所选文件", "Relink selection")) {
                                    center.relink(task.id, panel.draft)
                                    panel.clear()
                                }
                            }
                            SmallButton(label("延长 7 天", "Keep 7 days")) { center.act(task.id, TransferAction.Extend) }
                        }

                        TransferPhase.Mobile -> {
                            SmallButton(label("本次使用移动数据", "Use data once")) { center.act(task.id, TransferAction.MobileOnce) }
                        }

                        TransferPhase.ReceivingOffer, TransferPhase.ConfirmTarget -> {
                            Unit
                        }

                        else -> {
                            SmallButton(label("暂停", "Pause")) { center.act(task.id, TransferAction.Pause) }
                        }
                    }
                    SmallButton(label("限速", "Speed limit")) { limits = !limits }
                    SmallButton(
                        if (phase ==
                            TransferPhase.ReceivingOffer
                        ) {
                            label("拒绝", "Decline")
                        } else {
                            label("取消", "Cancel")
                        },
                    ) { center.act(task.id, TransferAction.Cancel) }
                }
            }
        }
        if (limits && !task.finished) RateEditor(label("任务", "Task"), task.limit, zh) { center.limit(task.id, it, task.outgoing) }
    }
}

@Composable
private fun ReceivePrompt(panel: FilePanelState, task: FileTask, zh: Boolean) {
    fun label(c: String, e: String) = if (zh) c else e
    var trust by remember(task.id) { mutableStateOf(false) }
    val quota = remember(task.id) { TextFieldState("10") }
    val bytes =
        quota.text
            .toString()
            .toLongOrNull()
            ?.takeIf { it in 1..1_000_000L }
            ?.times(GIB)
    val previous = panel.center.board.value.lastFolder
    val folder = panel.folder.takeIf { panel.choosing == task.id }.orEmpty()
    AnkiText(label("请核对来源和大小，选择本机接收目录。", "Check the sender and size, then choose a local folder."))
    SmallButton(label("选择保存位置", "Choose save location")) {
        panel.choosing = task.id
        panel.tools.chooseDestination()
    }
    if (previous.isNotEmpty() &&
        previous != folder
    ) {
        SmallButton(label("使用上次目录", "Use last folder")) {
            panel.choosing = task.id
            panel.folder = previous
        }
    }
    if (folder.isNotBlank()) AnkiText(folder)
    TransferSwitch(label("信任此设备并自动接收到该目录", "Trust this device for this folder"), trust) { trust = it }
    if (trust) {
        AnkiText(label("每日自动接收上限（GiB）", "Daily auto-receive limit (GiB)"))
        AnkiTextField(quota, Modifier.fillMaxWidth(), accessibilityLabel = "GiB")
    }
    AnkiButton(
        label("接收本批文件", "Accept batch"),
        { panel.center.accept(task.id, folder, trust, bytes ?: 0L) },
        enabled =
            folder.isNotBlank() && (!trust || bytes != null),
    )
}

private fun phaseText(phase: TransferPhase, zh: Boolean): String {
    val labels =
        when (phase) {
            TransferPhase.Queued -> "排队中" to "Queued"
            TransferPhase.Indexing -> "扫描文件" to "Indexing"
            TransferPhase.Connecting -> "连接中" to "Connecting"
            TransferPhase.Waiting -> "等待对方" to "Waiting for peer"
            TransferPhase.ReceivingOffer -> "待接收" to "Incoming files"
            TransferPhase.ConfirmTarget -> "确认位置" to "Confirm folder"
            TransferPhase.Transferring -> "传输中" to "Transferring"
            TransferPhase.Checking -> "正在校验" to "Verifying"
            TransferPhase.Paused -> "已暂停" to "Paused"
            TransferPhase.Mobile -> "已暂停 · 移动网络" to "Paused · Mobile data"
            TransferPhase.Interrupted -> "等待重连" to "Waiting for reconnect"
            TransferPhase.Failed -> "传输失败" to "Failed"
            TransferPhase.Complete -> "已校验" to "Verified"
            TransferPhase.Cancelled -> "已取消" to "Cancelled"
        }
    return if (zh) labels.first else labels.second
}

private fun errorText(error: String, zh: Boolean): String {
    val message =
        when (error) {
            "space" -> "空间不足，请预留至少 2 GiB。" to "Keep at least 2 GiB free."
            "changed" -> "源文件或断点已变化，请取消并重新选择。" to "Source or checkpoint changed. Cancel and select again."
            "checksum" -> "校验失败，未发布文件。" to "Checksum mismatch. File not published."
            "access", "io" -> "请检查文件、目录权限及可用空间。" to "Check file access, folder permissions and free space."
            "timeout" -> "确认超时" to "Confirmation timed out"
            "restart" -> "应用已重启，请手动继续。" to "Resume manually after restart."
            "network" -> "请检查网络和设备在线状态。" to "Check your network and the other device’s status."
            "peer" -> "对方暂停或正在传输。" to "Peer is paused or busy."
            "mobile" -> "切换到 Wi-Fi 后可以继续。" to "Waiting for Wi-Fi."
            "declined" -> "对方已取消。" to "Cancelled by peer."
            else -> "请检查文件名、目录和任务状态。" to "Check names, folders and task status."
        }
    return if (zh) message.first else message.second
}

internal fun humanBytes(bytes: Long): String {
    var base = 1L
    val labels = listOf("B", "KiB", "MiB", "GiB", "TiB", "PiB", "EiB")
    var i = 0
    while (bytes / base >= 1024 && i < labels.lastIndex) {
        i++
        base *= 1024
    }
    return if (i == 0) "$bytes B" else "${bytes / base}.${((bytes % base).toDouble() / base * 10).toInt()} ${labels[i]}"
}
