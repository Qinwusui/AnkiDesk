package io.github.ankidesk.feature.session

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.defaultMinSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawing
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp
import io.github.ankidesk.domain.device.DevicePlatform
import io.github.ankidesk.ui.designsystem.AnkiTheme

private data class VirtualKey(
    val label: String,
    val usage: Int,
    val weight: Float = 1f,
    val shiftLabel: String? = null,
    val repeatable: Boolean = false,
)

private val functionKeys =
    (0 until 12).map { VirtualKey("F${it + 1}", 0x3A + it) } +
        listOf(
            VirtualKey("Home", HID_HOME),
            VirtualKey("End", HID_END),
            VirtualKey("PgUp", HID_PAGE_UP),
            VirtualKey("PgDn", HID_PAGE_DOWN),
        )
private val numberRow =
    listOf(
        VirtualKey("`", 0x35, shiftLabel = "~"),
        VirtualKey("1", 0x1E, shiftLabel = "!"),
        VirtualKey("2", 0x1F, shiftLabel = "@"),
        VirtualKey("3", 0x20, shiftLabel = "#"),
        VirtualKey("4", 0x21, shiftLabel = "$"),
        VirtualKey("5", 0x22, shiftLabel = "%"),
        VirtualKey("6", 0x23, shiftLabel = "^"),
        VirtualKey("7", 0x24, shiftLabel = "&"),
        VirtualKey("8", 0x25, shiftLabel = "*"),
        VirtualKey("9", 0x26, shiftLabel = "("),
        VirtualKey("0", 0x27, shiftLabel = ")"),
        VirtualKey("-", 0x2D, shiftLabel = "_"),
        VirtualKey("=", 0x2E, shiftLabel = "+"),
        VirtualKey("⌫", HID_BACKSPACE, 1.4f, repeatable = true),
    )
private val qwertyRow1 =
    listOf(
        VirtualKey("Tab", HID_TAB, 1.3f),
        VirtualKey("Q", 0x14),
        VirtualKey("W", 0x1A),
        VirtualKey("E", 0x08),
        VirtualKey("R", 0x15),
        VirtualKey("T", 0x17),
        VirtualKey("Y", 0x1C),
        VirtualKey("U", 0x18),
        VirtualKey("I", 0x0C),
        VirtualKey("O", 0x12),
        VirtualKey("P", 0x13),
        VirtualKey("[", 0x2F, shiftLabel = "{"),
        VirtualKey("]", 0x30, shiftLabel = "}"),
        VirtualKey("\\", 0x31, shiftLabel = "|"),
    )
private val qwertyRow2 =
    listOf(
        VirtualKey("A", 0x04),
        VirtualKey("S", 0x16),
        VirtualKey("D", 0x07),
        VirtualKey("F", 0x09),
        VirtualKey("G", 0x0A),
        VirtualKey("H", 0x0B),
        VirtualKey("J", 0x0D),
        VirtualKey("K", 0x0E),
        VirtualKey("L", 0x0F),
        VirtualKey(";", 0x33, shiftLabel = ":"),
        VirtualKey("'", 0x34, shiftLabel = "\""),
        VirtualKey("↵", HID_ENTER, 1.6f),
    )
private val qwertyRow3 =
    listOf(
        VirtualKey("Z", 0x1D),
        VirtualKey("X", 0x1B),
        VirtualKey("C", 0x06),
        VirtualKey("V", 0x19),
        VirtualKey("B", 0x05),
        VirtualKey("N", 0x11),
        VirtualKey("M", 0x10),
        VirtualKey(",", 0x36, shiftLabel = "<"),
        VirtualKey(".", 0x37, shiftLabel = ">"),
        VirtualKey("/", 0x38, shiftLabel = "?"),
        VirtualKey("Del", HID_DELETE, 1.2f, repeatable = true),
    )

/** Translucent compact full-size virtual keyboard overlay for desktop shortcuts and text navigation. */
@Composable
internal fun SessionVirtualKeyboard(
    state: SessionUiState,
    strings: SessionStrings,
    onIntent: (SessionIntent) -> Unit,
    onClose: () -> Unit,
    modifier: Modifier = Modifier,
    compactLandscape: Boolean = false,
    onSwitchToIme: (() -> Unit)? = null,
) {
    val sessionId = state.remote.sessionId ?: return
    val keys = remember(sessionId) { SessionShortcutKeys(sessionId, onIntent) }
    var showFn by remember { mutableStateOf(false) }
    var capsLock by remember(sessionId) { mutableStateOf(false) }
    var translucent by remember { mutableStateOf(false) }
    val mac = state.peerPlatform == DevicePlatform.MacOs
    val shiftActive = HID_LEFT_SHIFT in keys.latched
    LaunchedEffect(sessionId) { keys.reset() }
    val shape = RoundedCornerShape(if (compactLandscape) 14.dp else 18.dp)
    val bgAlpha = if (translucent) 0.72f else 1f
    val rowGap = if (compactLandscape) 3.dp else 4.dp
    val maxWidthDp = if (compactLandscape) 860.dp else 760.dp
    val outerHorizontal = if (compactLandscape) 6.dp else 8.dp
    val outerVertical = if (compactLandscape) 3.dp else 6.dp
    val innerPadding = if (compactLandscape) 4.dp else 6.dp

    Column(
        modifier
            .windowInsetsPadding(WindowInsets.safeDrawing)
            .padding(horizontal = outerHorizontal, vertical = outerVertical)
            .widthIn(max = maxWidthDp)
            .fillMaxWidth()
            .clip(shape)
            .background(AnkiTheme.colors.surface.copy(alpha = bgAlpha))
            .border(1.dp, AnkiTheme.colors.borderStrong, shape)
            // Consume unconsumed touches inside the keyboard surface so gaps between keys do not hit the remote screen.
            .pointerInput(Unit) {
                awaitEachGesture {
                    val down = awaitFirstDown(requireUnconsumed = false)
                    down.consume()
                    do {
                        val event = awaitPointerEvent()
                        event.changes.forEach { it.consume() }
                    } while (event.changes.any { it.pressed })
                }
            }.padding(innerPadding),
        verticalArrangement = Arrangement.spacedBy(rowGap),
    ) {
        Row(
            Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.spacedBy(if (compactLandscape) 3.dp else 4.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Row(
                Modifier.weight(1f).horizontalScroll(rememberScrollState()),
                horizontalArrangement = Arrangement.spacedBy(if (compactLandscape) 3.dp else 4.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                KeyCap("Esc", compact = compactLandscape, onClick = { keys.chord(listOf(SessionKeyStroke(0x29))) })
                KeyCap("Fn", selected = showFn, compact = compactLandscape, onClick = { showFn = !showFn })
                KeyCap("Caps", selected = capsLock, compact = compactLandscape, onClick = { capsLock = !capsLock })
                val mods =
                    if (mac) {
                        listOf("⌘" to HID_COMMAND, "⌥" to HID_OPTION, "Ctrl" to HID_CONTROL, "⇧" to HID_LEFT_SHIFT)
                    } else {
                        listOf("Ctrl" to HID_CONTROL, "Alt" to HID_OPTION, "Win" to HID_COMMAND, "⇧" to HID_LEFT_SHIFT)
                    }
                mods.forEach { (label, usage) ->
                    KeyCap(label, selected = usage in keys.latched, compact = compactLandscape) { keys.toggle(usage) }
                }
            }
            KeyCap(
                if (strings.isZh) "半透" else "Glass",
                selected = translucent,
                compact = compactLandscape,
                onClick = { translucent = !translucent },
            )
            if (onSwitchToIme != null) {
                KeyCap(
                    if (strings.isZh) "输入法" else "IME",
                    compact = compactLandscape,
                    onClick = {
                        keys.reset()
                        onSwitchToIme()
                    },
                )
            }
            KeyCap(if (strings.isZh) "收起" else "Hide", compact = compactLandscape, onClick = {
                keys.reset()
                onClose()
            })
        }
        if (showFn) {
            Row(
                Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()),
                horizontalArrangement = Arrangement.spacedBy(3.dp),
            ) {
                functionKeys.forEach { item ->
                    KeyCap(item.label, compact = compactLandscape) { keys.chord(listOf(SessionKeyStroke(item.usage))) }
                }
            }
        }
        KeyRow(numberRow, keys, shiftActive, capsLock, compactLandscape)
        KeyRow(qwertyRow1, keys, shiftActive, capsLock, compactLandscape)
        KeyRow(qwertyRow2, keys, shiftActive, capsLock, compactLandscape)
        KeyRow(qwertyRow3, keys, shiftActive, capsLock, compactLandscape)
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(3.dp)) {
            KeyCap("←", repeatable = true, compact = compactLandscape) { keys.chord(listOf(SessionKeyStroke(0x50))) }
            KeyCap("↑", repeatable = true, compact = compactLandscape) { keys.chord(listOf(SessionKeyStroke(0x52))) }
            KeyCap("Space", modifier = Modifier.weight(1f), repeatable = true, compact = compactLandscape) {
                keys.chord(listOf(SessionKeyStroke(HID_SPACE)))
            }
            KeyCap("↓", repeatable = true, compact = compactLandscape) { keys.chord(listOf(SessionKeyStroke(0x51))) }
            KeyCap("→", repeatable = true, compact = compactLandscape) { keys.chord(listOf(SessionKeyStroke(0x4F))) }
        }
    }
}

@Composable
private fun KeyRow(
    items: List<VirtualKey>,
    keys: SessionShortcutKeys,
    shiftActive: Boolean,
    capsLock: Boolean,
    compactLandscape: Boolean,
) {
    Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(3.dp)) {
        items.forEach { item ->
            val isLetter = item.label.length == 1 && item.label[0] in 'A'..'Z'
            val hasNonShiftModifier = keys.latched.any { it != HID_LEFT_SHIFT }
            val displayLabel =
                when {
                    isLetter -> if (shiftActive xor capsLock) item.label else item.label.lowercase()
                    shiftActive && item.shiftLabel != null -> item.shiftLabel
                    else -> item.label
                }
            KeyCap(
                displayLabel,
                modifier = Modifier.weight(item.weight),
                repeatable = item.repeatable,
                compact = compactLandscape,
            ) {
                if (isLetter && capsLock && !hasNonShiftModifier) {
                    val strokeShift = !shiftActive
                    keys.chord(listOf(SessionKeyStroke(item.usage, shift = strokeShift)), modifiers = emptySet())
                } else {
                    keys.chord(listOf(SessionKeyStroke(item.usage)))
                }
            }
        }
    }
}

@Composable
private fun KeyCap(
    label: String,
    modifier: Modifier = Modifier,
    selected: Boolean = false,
    repeatable: Boolean = false,
    compact: Boolean = false,
    onClick: () -> Unit,
) {
    val colors = AnkiTheme.colors
    val shape = RoundedCornerShape(if (compact) 7.dp else 8.dp)
    val bg = if (selected) colors.primary else colors.surfaceInput
    val borderColor = if (selected) colors.primary else colors.border
    val fg = if (selected) colors.onPrimary else colors.textPrimary
    val minWidth = if (compact) 28.dp else 34.dp
    val minHeight = if (compact) 29.dp else 36.dp
    val horizontalPad = if (compact) 4.dp else 6.dp
    val verticalPad = if (compact) 2.dp else 4.dp
    val interactionModifier =
        if (repeatable) {
            Modifier.repeatingClickable(onPress = onClick)
        } else {
            Modifier.clickable(role = Role.Button, onClick = onClick)
        }
    Box(
        modifier
            .clip(shape)
            .background(bg)
            .border(1.dp, borderColor, shape)
            .semantics { this.selected = selected }
            .then(interactionModifier)
            .defaultMinSize(minWidth = minWidth, minHeight = minHeight)
            .padding(horizontal = horizontalPad, vertical = verticalPad),
        contentAlignment = Alignment.Center,
    ) {
        BasicText(label, style = AnkiTheme.typography.label.copy(color = fg), maxLines = 1)
    }
}
