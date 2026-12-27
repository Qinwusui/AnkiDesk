package io.github.ankidesk.feature.session

import android.content.Context
import android.graphics.Rect
import android.text.InputType
import android.view.KeyEvent
import android.view.View
import android.view.inputmethod.BaseInputConnection
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputConnection
import android.view.inputmethod.InputMethodManager
import android.view.inputmethod.TextAttribute
import android.widget.Toast
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.defaultMinSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.ime
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalWindowInfo
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.viewinterop.AndroidView
import kotlinx.coroutines.delay
import io.github.ankidesk.domain.device.DevicePlatform
import io.github.ankidesk.ui.designsystem.AnkiTheme

private const val IME_DISMISS_DEBOUNCE_MS = 150L
private const val COMPOSING_PREVIEW_LIMIT = 24

@Composable
internal actual fun sessionKeyboard(
    state: SessionUiState,
    strings: SessionStrings,
    onIntent: (SessionIntent) -> Unit,
    restoreViewportFocus: () -> Unit,
    compactLandscape: Boolean,
    onSwitchToFullKeyboard: () -> Unit,
): SessionKeyboardButton? {
    val caps = state.remote.capabilities
    val sessionId = state.remote.sessionId?.takeIf { caps.keyboardInput || caps.textInput } ?: return null
    val context = LocalContext.current
    val keyboardView = remember(context) { RemoteKeyboardView(context) }
    val dispatch by rememberUpdatedState(onIntent)
    var requested by remember { mutableStateOf(false) }
    var barCollapsed by remember(sessionId) { mutableStateOf(false) }
    var composingText by remember(sessionId) { mutableStateOf("") }
    val keys = remember(sessionId) { SessionShortcutKeys(sessionId) { dispatch(it) } }
    val windowFocused = LocalWindowInfo.current.isWindowFocused
    val mac = state.peerPlatform == DevicePlatform.MacOs
    val imeVisible = WindowInsets.ime.getBottom(LocalDensity.current) > 0
    var imeWasVisible by remember { mutableStateOf(false) }

    fun closeKeyboard() {
        requested = false
        barCollapsed = false
        imeWasVisible = false
        composingText = ""
        keyboardView.close()
        restoreViewportFocus()
    }

    LaunchedEffect(windowFocused, caps.keyboardInput) {
        if (!windowFocused || !caps.keyboardInput) keys.reset()
    }
    LaunchedEffect(requested, imeVisible) {
        if (requested) {
            if (imeVisible) {
                imeWasVisible = true
            } else if (imeWasVisible) {
                delay(IME_DISMISS_DEBOUNCE_MS)
                closeKeyboard()
            }
        }
    }
    DisposableEffect(keyboardView) { onDispose { keyboardView.close() } }
    AndroidView(factory = { keyboardView }, modifier = Modifier.size(1.dp), update = { view ->
        view.onKey = keys::onKey
        view.hasModifiers = { keys.latched.isNotEmpty() }
        view.onStrokes = keys::onStrokes
        view.keyboardInput = caps.keyboardInput
        view.textInput = caps.textInput
        view.onCommit = { text -> keys.commit(text, mac, view.onUnsupportedText) }
        view.onComposingChanged = { composingText = it }
        view.onRelease = {
            requested = false
            barCollapsed = false
            imeWasVisible = false
            composingText = ""
            keys.reset()
            dispatch(SessionIntent.ReleaseInputs)
        }
        view.onUnsupportedText = { Toast.makeText(context, strings.unsupportedKeyboardText, Toast.LENGTH_SHORT).show() }
    })
    val extras: (@Composable () -> Unit)? =
        if (requested && caps.keyboardInput && !barCollapsed) {
            ({
                AndroidShortcutRow(
                    mac = mac,
                    zh = strings.isZh,
                    keys = keys,
                    compactLandscape = compactLandscape,
                    composingText = composingText,
                    closeLabel = strings.closeKeyboard,
                    onSwitchToFullKeyboard = {
                        closeKeyboard()
                        onSwitchToFullKeyboard()
                    },
                    onCollapseBar = { barCollapsed = true },
                    onClose = ::closeKeyboard,
                )
            })
        } else {
            null
        }
    return SessionKeyboardButton(
        label = if (requested) strings.closeKeyboard else strings.openKeyboard,
        selected = requested,
        extras = extras,
        barCollapsed = requested && barCollapsed,
        onExpandBar = if (requested && barCollapsed) ({ barCollapsed = false }) else null,
    ) {
        if (requested) {
            closeKeyboard()
        } else {
            barCollapsed = false
            requested = keyboardView.open()
        }
    }
}

private const val FIRST_FUNCTION_KEY = 0x3A
private const val FUNCTION_KEY_COUNT = 12
private val macModifiers = listOf("⌘ Cmd" to HID_COMMAND, "⌥ Opt" to HID_OPTION, "Ctrl" to HID_CONTROL, "Shift" to HID_LEFT_SHIFT)
private val pcModifiers = listOf("Ctrl" to HID_CONTROL, "Shift" to HID_LEFT_SHIFT, "Alt" to HID_OPTION, "Cmd / Win" to HID_COMMAND)
private val macCompactModifiers = listOf("⌘" to HID_COMMAND, "⌥" to HID_OPTION, "Ctrl" to HID_CONTROL, "⇧" to HID_LEFT_SHIFT)
private val pcCompactModifiers = listOf("Ctrl" to HID_CONTROL, "Alt" to HID_OPTION, "Win" to HID_COMMAND, "⇧" to HID_LEFT_SHIFT)
private val navigationKeys = listOf("Esc" to 0x29, "Tab" to HID_TAB, "Del" to HID_DELETE, "←" to 0x50, "↑" to 0x52, "↓" to 0x51, "→" to 0x4F)
private val extendedNavKeys = listOf("Home" to HID_HOME, "End" to HID_END, "PgUp" to HID_PAGE_UP, "PgDn" to HID_PAGE_DOWN)
private val primaryCompactChords =
    listOf(
        Triple("复制", "Copy", 0x06),
        Triple("粘贴", "Paste", 0x19),
        Triple("全选", "All", HID_A),
        Triple("撤销", "Undo", 0x1D),
    )
private val repeatableNavUsages = setOf(HID_BACKSPACE, HID_DELETE, 0x4F, 0x50, 0x51, 0x52)
private val arrowLabels =
    mapOf(
        "←" to ("向左" to "Left arrow"),
        "↑" to ("向上" to "Up arrow"),
        "↓" to ("向下" to "Down arrow"),
        "→" to ("向右" to "Right arrow"),
    )

@Composable
private fun CompactKeyChip(
    text: String,
    compact: Boolean,
    onClick: () -> Unit,
    selected: Boolean = false,
    repeatable: Boolean = false,
    darkSurface: Boolean = false,
    accessibilityLabel: String? = null,
) {
    val minHeight = if (compact) 28.dp else 38.dp
    val minWidth = if (compact) 30.dp else 40.dp
    val horizontalPadding = if (compact) 6.dp else 10.dp
    val verticalPadding = if (compact) 2.dp else 6.dp
    val cornerRadius = if (compact) 7.dp else 12.dp
    val background =
        when {
            selected -> AnkiTheme.colors.primary
            else -> AnkiTheme.colors.surfaceInput
        }
    val borderColor = if (selected) AnkiTheme.colors.primary else AnkiTheme.colors.border
    val textColor =
        when {
            selected -> AnkiTheme.colors.onPrimary
            else -> AnkiTheme.colors.textPrimary
        }
    val interactionModifier =
        if (repeatable) {
            Modifier.repeatingClickable(onPress = onClick)
        } else {
            Modifier.clickable(role = Role.Button, onClick = onClick)
        }
    Box(
        Modifier
            .clip(RoundedCornerShape(cornerRadius))
            .background(background)
            .border(1.dp, borderColor, RoundedCornerShape(cornerRadius))
            .semantics {
                this.selected = selected
                if (accessibilityLabel != null) contentDescription = accessibilityLabel
            }.then(interactionModifier)
            .defaultMinSize(minWidth = minWidth, minHeight = minHeight)
            .padding(horizontal = horizontalPadding, vertical = verticalPadding),
        contentAlignment = Alignment.Center,
    ) {
        BasicText(
            text,
            style = AnkiTheme.typography.label.copy(color = textColor),
            maxLines = 1,
        )
    }
}

@Composable
private fun ComposingPreviewPill(text: String, maxWidthDp: Int, darkSurface: Boolean = false) {
    val bg = AnkiTheme.colors.accentTint
    val fg = AnkiTheme.colors.primary
    Box(
        Modifier
            .widthIn(max = maxWidthDp.dp)
            .clip(RoundedCornerShape(7.dp))
            .background(bg)
            .border(1.dp, AnkiTheme.colors.accentBorder, RoundedCornerShape(7.dp))
            .padding(horizontal = 7.dp, vertical = 2.dp),
        contentAlignment = Alignment.Center,
    ) {
        BasicText(
            text.takeLast(COMPOSING_PREVIEW_LIMIT),
            style = AnkiTheme.typography.label.copy(color = fg),
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
        )
    }
}

@Composable
private fun AndroidShortcutRow(
    mac: Boolean,
    zh: Boolean,
    keys: SessionShortcutKeys,
    compactLandscape: Boolean,
    composingText: String,
    closeLabel: String,
    onSwitchToFullKeyboard: () -> Unit,
    onCollapseBar: () -> Unit,
    onClose: () -> Unit,
) {
    val edit = setOf(if (mac) HID_COMMAND else HID_CONTROL)
    val switch = setOf(if (mac) HID_COMMAND else HID_OPTION)
    val fullLabel = if (zh) "全键盘" else "Full"
    val collapseLabel = if (zh) "折叠快捷栏" else "Collapse shortcut bar"
    if (compactLandscape) {
        val modifierKeys = if (mac) macCompactModifiers else pcCompactModifiers
        Row(
            Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.spacedBy(3.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            if (composingText.isNotBlank()) {
                ComposingPreviewPill(composingText, maxWidthDp = 100, darkSurface = true)
            }
            Row(
                Modifier.weight(1f).horizontalScroll(rememberScrollState()),
                horizontalArrangement = Arrangement.spacedBy(3.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                modifierKeys.forEach { (label, key) ->
                    CompactKeyChip(
                        label,
                        compact = true,
                        darkSurface = true,
                        onClick = { keys.toggle(key) },
                        selected = key in keys.latched,
                    )
                }
                when {
                    keys.latched.isNotEmpty() -> {
                        ShortcutLetters(keys, compact = true, darkSurface = true)
                        CompactKeyChip("Tab", compact = true, darkSurface = true, onClick = { keys.chord(listOf(SessionKeyStroke(HID_TAB))) })
                        CompactKeyChip("Esc", compact = true, darkSurface = true, onClick = { keys.chord(listOf(SessionKeyStroke(0x29))) })
                        CompactKeyChip("↵", compact = true, darkSurface = true, onClick = { keys.chord(listOf(SessionKeyStroke(HID_ENTER))) })
                    }

                    keys.expanded -> {
                        repeat(FUNCTION_KEY_COUNT) { i ->
                            CompactKeyChip("F${i + 1}", compact = true, darkSurface = true, onClick = {
                                keys.chord(listOf(SessionKeyStroke(FIRST_FUNCTION_KEY + i)))
                            })
                        }
                        extendedNavKeys.forEach { (label, key) ->
                            CompactKeyChip(label, compact = true, darkSurface = true, onClick = { keys.chord(listOf(SessionKeyStroke(key))) })
                        }
                        CompactKeyChip("↵", compact = true, darkSurface = true, onClick = { keys.chord(listOf(SessionKeyStroke(HID_ENTER))) })
                        CompactKeyChip(
                            "⌫",
                            compact = true,
                            darkSurface = true,
                            repeatable = true,
                            onClick = { keys.chord(listOf(SessionKeyStroke(HID_BACKSPACE))) },
                            accessibilityLabel = if (zh) "退格" else "Backspace",
                        )
                    }

                    else -> {
                        navigationKeys.forEach { (label, key) ->
                            val name = arrowLabels[label]?.let { if (zh) it.first else it.second }
                            CompactKeyChip(
                                label,
                                compact = true,
                                darkSurface = true,
                                repeatable = key in repeatableNavUsages,
                                onClick = { keys.chord(listOf(SessionKeyStroke(key))) },
                                accessibilityLabel = name,
                            )
                        }
                        primaryCompactChords.forEach { (zhLabel, enLabel, usage) ->
                            CompactKeyChip(if (zh) zhLabel else enLabel, compact = true, darkSurface = true, onClick = {
                                keys.chord(listOf(SessionKeyStroke(usage)), edit)
                            })
                        }
                        CompactKeyChip(if (zh) "切应用" else "Switch", compact = true, darkSurface = true, onClick = {
                            keys.chord(listOf(SessionKeyStroke(HID_TAB)), switch)
                        })
                        CompactKeyChip(if (zh) "剪切" else "Cut", compact = true, darkSurface = true, onClick = {
                            keys.chord(listOf(SessionKeyStroke(0x1B)), edit)
                        })
                    }
                }
            }
            CompactKeyChip("Fn", compact = true, darkSurface = true, selected = keys.expanded, onClick = { keys.expanded = !keys.expanded })
            CompactKeyChip(fullLabel, compact = true, darkSurface = true, onClick = onSwitchToFullKeyboard)
            CompactKeyChip("⌄", compact = true, darkSurface = true, onClick = onCollapseBar, accessibilityLabel = collapseLabel)
            CompactKeyChip("✕", compact = true, darkSurface = true, onClick = onClose, accessibilityLabel = closeLabel)
        }
        return
    }
    val modifierKeys = if (mac) macModifiers else pcModifiers
    val fnLabel = if (keys.expanded) (if (zh) "收起F" else "Hide F") else "F1-12"
    Column(Modifier.heightIn(max = 200.dp).verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(4.dp)) {
        if (composingText.isNotBlank()) {
            ComposingPreviewPill(composingText, maxWidthDp = 260)
        }
        Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(4.dp), verticalAlignment = Alignment.CenterVertically) {
            Row(Modifier.weight(1f).horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                modifierKeys.forEach { (label, key) ->
                    CompactKeyChip(label, compact = false, onClick = { keys.toggle(key) }, selected = key in keys.latched)
                }
                navigationKeys.forEach { (label, key) ->
                    val name = arrowLabels[label]?.let { if (zh) it.first else it.second }
                    CompactKeyChip(
                        label,
                        compact = false,
                        repeatable = key in repeatableNavUsages,
                        onClick = { keys.chord(listOf(SessionKeyStroke(key))) },
                        accessibilityLabel = name,
                    )
                }
            }
            CompactKeyChip(fnLabel, compact = false, selected = keys.expanded, onClick = { keys.expanded = !keys.expanded })
            CompactKeyChip(fullLabel, compact = false, onClick = onSwitchToFullKeyboard)
            CompactKeyChip("⌄", compact = false, onClick = onCollapseBar, accessibilityLabel = collapseLabel)
            CompactKeyChip("✕", compact = false, onClick = onClose, accessibilityLabel = closeLabel)
        }
        if (keys.latched.isNotEmpty()) {
            Row(Modifier.horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                ShortcutLetters(keys, compact = false)
            }
        } else {
            Row(Modifier.horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                val labels = if (zh) listOf("全选", "复制", "粘贴", "剪切", "撤销") else listOf("Select all", "Copy", "Paste", "Cut", "Undo")
                labels.zip(editingKeys).forEach { (label, usage) ->
                    CompactKeyChip(label, compact = false, onClick = { keys.chord(listOf(SessionKeyStroke(usage)), edit) })
                }
                CompactKeyChip(if (zh) "切换应用" else "Switch app", compact = false, onClick = {
                    keys.chord(listOf(SessionKeyStroke(HID_TAB)), switch)
                })
            }
        }
        if (keys.expanded) {
            Row(Modifier.horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                repeat(FUNCTION_KEY_COUNT) { i ->
                    CompactKeyChip("F${i + 1}", compact = false, onClick = {
                        keys.chord(listOf(SessionKeyStroke(FIRST_FUNCTION_KEY + i)))
                    })
                }
                extendedNavKeys.forEach { (label, key) ->
                    CompactKeyChip(label, compact = false, onClick = { keys.chord(listOf(SessionKeyStroke(key))) })
                }
                CompactKeyChip("↵", compact = false, onClick = { keys.chord(listOf(SessionKeyStroke(HID_ENTER))) })
                CompactKeyChip(
                    "⌫",
                    compact = false,
                    repeatable = true,
                    onClick = { keys.chord(listOf(SessionKeyStroke(HID_BACKSPACE))) },
                    accessibilityLabel = if (zh) "退格" else "Backspace",
                )
            }
        }
    }
}

// Some IMEs keep Pinyin entirely inside their own candidate window. Offer unambiguous
// hardware keys without interpreting a user's uncommitted text as a command.
@Composable
private fun ShortcutLetters(keys: SessionShortcutKeys, compact: Boolean, darkSurface: Boolean = false) {
    val letters = "ACVXZSTWFRBDEGHIJKLMNOPQUY"
    letters.forEach { letter ->
        CompactKeyChip(letter.toString(), compact = compact, darkSurface = darkSurface, onClick = {
            keys.chord(listOf(SessionKeyStroke(HID_A + (letter - 'A'))))
        })
    }
}

/** Supplies the system IME with an editor connection without displaying or storing a local text field. */
private class RemoteKeyboardView(context: Context) : View(context) {
    var onKey: (Int, Boolean) -> Unit = { _, _ -> }
    var hasModifiers: () -> Boolean = { false }
    var onStrokes: (List<SessionKeyStroke>) -> Unit = {}
    var onCommit: (String) -> Unit = {}
    var onComposingChanged: (String) -> Unit = {}
    var keyboardInput = false
    var textInput = false
    var onRelease: () -> Unit = {}
    var onUnsupportedText: () -> Unit = {}
    private val ime = context.getSystemService(InputMethodManager::class.java)
    private var listening = false
    private var connection: RemoteInputConnection? = null
    private val acceptsKeys: Boolean get() = listening && hasFocus()

    init {
        isFocusableInTouchMode = true
        importantForAccessibility = IMPORTANT_FOR_ACCESSIBILITY_NO
    }

    fun open(): Boolean {
        listening = true
        if (!requestFocus()) {
            listening = false
            return false
        }
        post { if (listening && hasFocus()) ime.showSoftInput(this, 0) }
        return true
    }

    fun close() {
        if (!listening) return
        listening = false
        shortcutKeys.clear()
        connection = null
        onComposingChanged("")
        windowToken?.let { ime.hideSoftInputFromWindow(it, 0) }
        clearFocus()
        onRelease()
    }

    override fun onFocusChanged(gainFocus: Boolean, direction: Int, previouslyFocusedRect: Rect?) {
        super.onFocusChanged(gainFocus, direction, previouslyFocusedRect)
        if (!gainFocus && listening) close()
    }

    override fun onCheckIsTextEditor(): Boolean = listening

    override fun onCreateInputConnection(outAttrs: EditorInfo): InputConnection? {
        if (!listening) return null
        outAttrs.inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_MULTI_LINE
        outAttrs.imeOptions = EditorInfo.IME_FLAG_NO_EXTRACT_UI or EditorInfo.IME_FLAG_NO_FULLSCREEN or
            EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING or EditorInfo.IME_FLAG_NO_ENTER_ACTION
        return RemoteInputConnection().also { connection = it }
    }

    // A composing IME can consume the letter down but deliver its up to the view.
    // Handle explicitly armed hardware chords before the IME, keeping normal composition intact.
    private val shortcutKeys = mutableSetOf<Int>()

    override fun onKeyPreIme(keyCode: Int, event: KeyEvent): Boolean {
        val usage = androidKeyUsage(keyCode)
        val pressed = event.action == KeyEvent.ACTION_DOWN && hasModifiers()
        val chord = usage != null && usage < HID_CONTROL && (pressed || keyCode in shortcutKeys)
        if (chord && forwardKey(event)) {
            if (pressed) {
                shortcutKeys.add(keyCode)
            } else if (event.action == KeyEvent.ACTION_UP) {
                shortcutKeys.remove(keyCode)
            }
            return true
        }
        return super.onKeyPreIme(keyCode, event)
    }

    override fun onKeyDown(keyCode: Int, event: KeyEvent): Boolean = forwardKey(event) || super.onKeyDown(keyCode, event)

    override fun onKeyUp(keyCode: Int, event: KeyEvent): Boolean = forwardKey(event) || super.onKeyUp(keyCode, event)

    private fun forwardKey(event: KeyEvent): Boolean {
        val isKeyPress = event.action == KeyEvent.ACTION_DOWN || event.action == KeyEvent.ACTION_UP
        val usage = androidKeyUsage(event.keyCode)?.takeIf { keyboardInput }
        if (!acceptsKeys || !isKeyPress || usage == null) return false
        onKey(usage, event.action == KeyEvent.ACTION_DOWN)
        return true
    }

    private inner class RemoteInputConnection : BaseInputConnection(this@RemoteKeyboardView, true) {
        private var composing = ""
        private val synthesizedKeys = mutableSetOf<Int>()
        private val active: Boolean get() = acceptsKeys && connection === this

        private fun updateComposing(value: String) {
            if (composing != value) {
                composing = value
                onComposingChanged(value)
            }
        }

        override fun sendKeyEvent(event: KeyEvent): Boolean {
            val usage = androidKeyUsage(event.keyCode)?.takeIf { active && keyboardInput } ?: return false
            val isShiftKey = usage == HID_LEFT_SHIFT || usage == HID_RIGHT_SHIFT
            val needsShift = event.action == KeyEvent.ACTION_DOWN && event.isShiftPressed && !isShiftKey
            return when {
                event.action == KeyEvent.ACTION_UP && synthesizedKeys.remove(usage) -> {
                    true
                }

                needsShift -> {
                    synthesizedKeys.add(usage)
                    onStrokes(listOf(SessionKeyStroke(usage, shift = true)))
                    true
                }

                else -> {
                    forwardKey(event)
                }
            }
        }

        override fun performEditorAction(editorAction: Int): Boolean {
            if (!active || !keyboardInput) return false
            onStrokes(listOf(SessionKeyStroke(HID_ENTER)))
            return true
        }

        override fun setComposingText(text: CharSequence, newCursorPosition: Int): Boolean {
            if (!active || text.length > MAX_KEYBOARD_COMMIT_LENGTH) return false
            updateComposing(text.toString())
            return true
        }

        override fun setComposingText(text: CharSequence, newCursorPosition: Int, textAttribute: TextAttribute?): Boolean =
            setComposingText(text, newCursorPosition)

        override fun setComposingRegion(start: Int, end: Int): Boolean = active

        override fun getTextBeforeCursor(n: Int, flags: Int): CharSequence = if (active && n >= 0) composing.takeLast(n) else ""

        override fun getTextAfterCursor(n: Int, flags: Int): CharSequence = ""

        override fun getSelectedText(flags: Int): CharSequence? = null

        override fun finishComposingText(): Boolean {
            if (!active) return false
            // The preedit string is local to the IME; only explicit commits reach the remote field.
            updateComposing("")
            return true
        }

        override fun replaceText(
            start: Int,
            end: Int,
            text: CharSequence,
            newCursorPosition: Int,
            textAttribute: TextAttribute?,
        ): Boolean = commitText(text, newCursorPosition)

        override fun commitText(text: CharSequence, newCursorPosition: Int, textAttribute: TextAttribute?): Boolean =
            commitText(text, newCursorPosition)

        override fun commitText(text: CharSequence, newCursorPosition: Int): Boolean {
            if (!active) return false
            updateComposing("")
            val canSend = text.length <= MAX_KEYBOARD_COMMIT_LENGTH && (textInput || (keyboardInput && sessionKeyStrokes(text) != null))
            if (canSend) {
                if (text.isNotEmpty()) onCommit(text.toString())
            } else {
                onUnsupportedText()
            }
            return canSend
        }

        override fun deleteSurroundingText(beforeLength: Int, afterLength: Int): Boolean {
            if (!active || beforeLength !in 0..MAX_KEYBOARD_STROKES || afterLength !in 0..MAX_KEYBOARD_STROKES - beforeLength) return false
            if (composing.isNotEmpty()) {
                updateComposing(composing.dropLast(minOf(beforeLength, composing.length)))
            } else if (keyboardInput) {
                onStrokes(List(beforeLength) { SessionKeyStroke(HID_BACKSPACE) } + List(afterLength) { SessionKeyStroke(HID_DELETE) })
            }
            return true
        }

        override fun deleteSurroundingTextInCodePoints(beforeLength: Int, afterLength: Int): Boolean =
            deleteSurroundingText(beforeLength, afterLength)
    }
}

@Composable
internal actual fun SessionViewportKeyboard(
    focus: FocusRequester,
    state: SessionUiState,
    enabled: Boolean,
    onIntent: (SessionIntent) -> Unit,
) = SessionPhysicalKeyTarget(focus, state, enabled, onIntent)
