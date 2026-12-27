package io.github.ankidesk.feature.session

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.awt.ComposeWindow
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.platform.LocalWindowInfo
import io.github.ankidesk.domain.session.PeerCapabilities
import io.github.ankidesk.domain.session.RemoteSessionPhase
import io.github.ankidesk.domain.session.RemoteSessionState
import java.awt.EventQueue
import java.awt.KeyboardFocusManager
import java.awt.Robot
import java.awt.event.InputEvent
import java.awt.event.InputMethodEvent
import java.awt.event.KeyEvent
import java.io.File
import java.text.AttributedString
import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.TimeUnit

/** Runs on a dedicated interactive desktop. Real typing and AWT IME events share the production focus target. */
object SessionDesktopNativeAcceptance {
    @JvmStatic
    fun main(args: Array<String>) {
        val result = File(args.single())
        val events = LinkedBlockingQueue<SessionIntent>()
        val details = java.util.concurrent.ConcurrentLinkedQueue<String>()
        val toolkit = java.awt.Toolkit.getDefaultToolkit()
        val monitor =
            java.awt.event.AWTEventListener { event ->
                when (event) {
                    is KeyEvent -> details.add("key ${event.id}, code=${event.keyCode}, char=${event.keyChar.code}")
                    is InputMethodEvent -> details.add("ime ${event.id}, committed=${event.committedCharacterCount}")
                }
            }
        toolkit.addAWTEventListener(monitor, java.awt.AWTEvent.KEY_EVENT_MASK or java.awt.AWTEvent.INPUT_METHOD_EVENT_MASK)
        var opened: ComposeWindow? = null
        try {
            openWindow({ opened = it }) {
                details.add("intent ${it::class.simpleName}")
                events.offer(it)
            }
            val window = checkNotNull(opened)
            val robot = Robot().apply { autoDelay = 35 }
            focusWindow(window, robot)
            EventQueue.invokeAndWait {
                val context = checkNotNull(focusComponent(window)).inputContext
                val changed = context.selectInputMethod(java.util.Locale.US)
                details.add("select en-US: $changed, current=${context.locale}")
                if (!changed && context.isCompositionEnabled) context.setCompositionEnabled(false)
            }
            events.clear()
            checkTyping(window, robot, events)
            result.writeText("PASS: English once; Chinese commit only; physical Backspace down/up\n")
        } catch (error: Throwable) {
            result.writeText(error.stackTraceToString() + "\n" + details.joinToString("\n"))
            throw error
        } finally {
            toolkit.removeAWTEventListener(monitor)
            opened?.let { window -> EventQueue.invokeAndWait { window.dispose() } }
        }
    }

    private fun openWindow(onCreated: (ComposeWindow) -> Unit, send: (SessionIntent) -> Unit) {
        EventQueue.invokeAndWait {
            val window = ComposeWindow().also(onCreated)
            window.title = "AnkiDesk keyboard acceptance"
            window.setSize(520, 300)
            window.setLocationRelativeTo(null)
            window.isAlwaysOnTop = true
            window.setContent {
                val focus = remember { FocusRequester() }
                val state =
                    SessionUiState(
                        remote =
                            RemoteSessionState(
                                sessionId = "fixture",
                                phase = RemoteSessionPhase.Active,
                                capabilities = PeerCapabilities(textInput = true, keyboardInput = true),
                            ),
                    )
                val enabled = LocalWindowInfo.current.isWindowFocused
                Box(Modifier.fillMaxSize()) {
                    SessionViewportKeyboard(focus, state, enabled) {
                        send(it)
                    }
                }
                LaunchedEffect(enabled) { if (enabled) focus.requestFocus() }
            }
            window.isVisible = true
            window.toFront()
            window.requestFocus()
        }
    }

    private fun focusWindow(window: ComposeWindow, robot: Robot) {
        lateinit var center: java.awt.Point
        EventQueue.invokeAndWait { center = window.locationOnScreen.apply { translate(window.width / 2, window.height / 2) } }
        val previousMouse =
            java.awt.MouseInfo
                .getPointerInfo()
                .location
        try {
            robot.mouseMove(center.x, center.y)
            robot.mousePress(InputEvent.BUTTON1_DOWN_MASK)
            robot.mouseRelease(InputEvent.BUTTON1_DOWN_MASK)
        } finally {
            robot.mouseMove(previousMouse.x, previousMouse.y)
        }
        var ready = false
        repeat(60) {
            if (!ready) {
                EventQueue.invokeAndWait { ready = focusComponent(window)?.inputMethodRequests != null }
                if (!ready) Thread.sleep(100)
            }
        }
        check(ready) {
            val focusManager = KeyboardFocusManager.getCurrentKeyboardFocusManager()
            "No focused native IME target: active=${window.isActive}, focusedWindow=${focusManager.focusedWindow}, " +
                "focusOwner=${focusManager.focusOwner}, requests=${focusComponent(window)?.inputMethodRequests}"
        }
    }

    private fun checkTyping(window: ComposeWindow, robot: Robot, events: LinkedBlockingQueue<SessionIntent>) {
        val english = StringBuilder()
        for (letter in listOf(KeyEvent.VK_A, KeyEvent.VK_B, KeyEvent.VK_C)) {
            robot.keyPress(letter)
            robot.keyRelease(letter)
        }
        while (english.length < 3) english.append(nextCommitted(events))
        check(english.toString() == "abc") { "Expected three English characters, got $english" }

        sendIme(window, "zhongwen", 0)
        check(events.poll(500, TimeUnit.MILLISECONDS) !is SessionKeyboardCommit) { "Unconfirmed IME text escaped" }
        sendIme(window, "中文", 2)
        check(nextCommitted(events) == "中文")

        robot.keyPress(KeyEvent.VK_BACK_SPACE)
        robot.keyRelease(KeyEvent.VK_BACK_SPACE)
        check(nextKey(events) == SessionIntent.KeyHid(0x2a, true, "fixture"))
        check(nextKey(events) == SessionIntent.KeyHid(0x2a, false, "fixture"))
    }

    private fun nextCommitted(events: LinkedBlockingQueue<SessionIntent>): String {
        var next = events.poll(5, TimeUnit.SECONDS)
        while (next == SessionIntent.ReleaseInputs) next = events.poll(5, TimeUnit.SECONDS)
        val event = next as? SessionKeyboardCommit ?: error("Expected text commit; got $next")
        check(event.preferText && event.sessionId == "fixture")
        return event.text
    }

    private fun nextKey(events: LinkedBlockingQueue<SessionIntent>) = events.poll(5, TimeUnit.SECONDS) as? SessionIntent.KeyHid

    private fun focusComponent(window: ComposeWindow) =
        KeyboardFocusManager
            .getCurrentKeyboardFocusManager()
            .focusOwner
            ?.takeIf { javax.swing.SwingUtilities.getWindowAncestor(it) == window }

    private fun sendIme(window: ComposeWindow, text: String, committed: Int) {
        EventQueue.invokeAndWait {
            val target = checkNotNull(focusComponent(window))
            target.dispatchEvent(
                InputMethodEvent(
                    target,
                    InputMethodEvent.INPUT_METHOD_TEXT_CHANGED,
                    AttributedString(text).iterator,
                    committed,
                    null,
                    null,
                ),
            )
        }
    }
}
