package io.github.ankidesk.host.android

import android.accessibilityservice.AccessibilityService
import android.accessibilityservice.GestureDescription
import android.accessibilityservice.InputMethod
import android.annotation.TargetApi
import android.graphics.Path
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.view.accessibility.AccessibilityEvent
import android.view.accessibility.AccessibilityNodeInfo
import android.view.inputmethod.EditorInfo
import kotlinx.coroutines.suspendCancellableCoroutine
import io.github.ankidesk.domain.session.RemoteInputCommand
import io.github.ankidesk.domain.session.RemoteSystemAction
import io.github.ankidesk.domain.session.RemoteTouchKind
import io.github.ankidesk.host.core.UsbHidKeyMap
import kotlin.coroutines.resume
import kotlin.coroutines.resumeWithException

private const val TAP_MS = 60L
private const val LONG_PRESS_MS = 650L
private const val SWIPE_DEFAULT_MS = 220L
private const val NATIVE_CALLBACK_GRACE_MS = 1_000L

@Suppress("TooManyFunctions") // Android service lifecycle plus the supported input command dispatchers.
class AnkiAccessibilityService : AccessibilityService() {
    private val editorKeys = AndroidEditorKeys()
    private val mainHandler = Handler(Looper.getMainLooper())
    private val inputQueue: AndroidInputQueue get() = sharedInput!!.queue

    override fun onServiceConnected() {
        super.onServiceConnected()
        if (sharedInput == null) {
            val context = applicationContext
            sharedInput = AndroidInputOwner(SystemClock::uptimeMillis) { AndroidDisplayGeometry.read(context) }
        }
        sharedInput!!.bind(this, ::dispatchCommand)
        nativeInputHealthy = !inputQueue.quarantined
        instance = this
        android.util.Log.i("AnkiDeskInput", "connected service=${System.identityHashCode(this)} pid=${android.os.Process.myPid()}")
        AndroidHostState.notifyAvailabilityChanged()
    }

    override fun onAccessibilityEvent(event: AccessibilityEvent?) = Unit

    override fun onInterrupt() = Unit

    @TargetApi(33)
    override fun onCreateInputMethod(): InputMethod =
        object : InputMethod(this) {
            override fun onStartInput(attribute: EditorInfo, restarting: Boolean) {
                editorKeys.release(null)
                super.onStartInput(attribute, restarting)
            }

            override fun onFinishInput() {
                editorKeys.release(null)
                super.onFinishInput()
            }
        }

    private fun releaseEditorKeys() {
        if (Build.VERSION.SDK_INT >= 33) editorKeys.release(inputMethod?.currentInputConnection)
    }

    private fun sendEditorKey(command: RemoteInputCommand.Key) {
        if (Build.VERSION.SDK_INT >= 33) {
            val connection = inputMethod?.currentInputConnection
            if (connection != null) {
                editorKeys.send(connection, command.usbHidUsage, command.down)
                return
            }
        }
        if (command.down && UsbHidKeyMap.isAndroidBackKey(command.usbHidUsage)) performGlobalAction(GLOBAL_ACTION_BACK)
    }

    override fun onUnbind(intent: android.content.Intent?): Boolean {
        android.util.Log.i("AnkiDeskInput", "unbind service=${System.identityHashCode(this)}")
        if (instance === this) {
            releaseEditorKeys()
            sharedInput?.unbind(this)
            instance = null
        }
        AndroidHostState.notifyAvailabilityChanged()
        return super.onUnbind(intent)
    }

    fun handleInput(command: RemoteInputCommand) {
        val geometry = AndroidDisplayGeometry.read(applicationContext)
        mainHandler.post {
            if (nativeInputHealthy) {
                sharedInput?.submit(this, command, geometry)
                if (inputQueue.quarantined) {
                    nativeInputHealthy = false
                    AndroidHostState.notifyAvailabilityChanged()
                }
            }
        }
    }

    private fun dispatchCommand(command: RemoteInputCommand, done: () -> Unit) {
        val geometry = inputQueue.geometry ?: AndroidDisplayGeometry.read(this)
        val w = geometry.width - 1
        val h = geometry.height - 1
        when (command) {
            is RemoteInputCommand.TouchGesture -> {
                dispatchTouch(command, w, h, done)
            }

            is RemoteInputCommand.MouseButton -> {
                done()
            }

            is RemoteInputCommand.MouseWheel -> {
                dispatchWheelSwipe(command, w, h, done)
            }

            is RemoteInputCommand.Text -> {
                applyTextInput(command.text)
                done()
            }

            is RemoteInputCommand.SystemAction -> {
                triggerSystemAction(command.action)
                done()
            }

            is RemoteInputCommand.Key -> {
                sendEditorKey(command)
                done()
            }

            is RemoteInputCommand.MovePointer -> {
                done()
            }
        }
    }

    private fun dispatchTouch(cmd: RemoteInputCommand.TouchGesture, w: Int, h: Int, done: () -> Unit) {
        val sx = cmd.startNormX.coerceIn(0f, 1f) * w
        val sy = cmd.startNormY.coerceIn(0f, 1f) * h
        val ex = cmd.endNormX.coerceIn(0f, 1f) * w
        val ey = cmd.endNormY.coerceIn(0f, 1f) * h
        when (cmd.kind) {
            RemoteTouchKind.Tap -> {
                dispatchPath(Path().apply { moveTo(sx, sy) }, TAP_MS, done)
            }

            RemoteTouchKind.LongPress -> {
                dispatchPath(Path().apply { moveTo(sx, sy) }, LONG_PRESS_MS, done)
            }

            RemoteTouchKind.Swipe -> {
                val p =
                    Path().apply {
                        moveTo(sx, sy)
                        lineTo(ex, ey)
                    }
                val dur = cmd.durationMs.toLong().takeIf { it > 0L } ?: SWIPE_DEFAULT_MS
                dispatchPath(p, dur, done)
            }
        }
    }

    private fun dispatchWheelSwipe(cmd: RemoteInputCommand.MouseWheel, w: Int, h: Int, done: () -> Unit) {
        val x = cmd.normX.coerceIn(0f, 1f) * w
        val y = cmd.normY.coerceIn(0f, 1f) * h
        val dy = (cmd.deltaY * h * 0.12f).coerceIn(-h * 0.35f, h * 0.35f)
        val p =
            Path().apply {
                moveTo(x, y)
                lineTo(x, (y + dy).coerceIn(1f, (h - 1).toFloat()))
            }
        dispatchPath(p, SWIPE_DEFAULT_MS, done)
    }

    private fun dispatchPath(path: Path, durationMs: Long, done: () -> Unit) {
        val boundedDuration = durationMs.coerceIn(20L, 5_000L)
        val stroke = GestureDescription.StrokeDescription(path, 0L, boundedDuration)
        val gesture = GestureDescription.Builder().addStroke(stroke).build()
        var finished = false
        val watchdog =
            Runnable {
                if (!finished && inputQueue.nativeCompletionMissing(done)) {
                    nativeInputHealthy = false
                    android.util.Log.e("AnkiDeskInput", "Native gesture completion unavailable; remote input quarantined")
                    AndroidHostState.notifyAvailabilityChanged()
                }
            }
        val complete = {
            if (!finished) {
                finished = true
                mainHandler.removeCallbacks(watchdog)
                val wasHealthy = nativeInputHealthy
                done()
                nativeInputHealthy = !inputQueue.quarantined
                if (wasHealthy != nativeInputHealthy) AndroidHostState.notifyAvailabilityChanged()
            }
        }
        val accepted =
            dispatchGesture(
                gesture,
                object : GestureResultCallback() {
                    override fun onCompleted(gestureDescription: GestureDescription?) = complete()

                    override fun onCancelled(gestureDescription: GestureDescription?) = complete()
                },
                mainHandler,
            )
        if (accepted) mainHandler.postDelayed(watchdog, boundedDuration + NATIVE_CALLBACK_GRACE_MS) else complete()
    }

    private fun applyTextInput(text: String) {
        if (Build.VERSION.SDK_INT >= 33) {
            inputMethod?.currentInputConnection?.let { editor ->
                editor.commitText(text, 1, null)
                return
            }
        }
        val focused = rootInActiveWindow?.findFocus(AccessibilityNodeInfo.FOCUS_INPUT) ?: return
        val replacement = insertAtSelection(focused.text?.toString().orEmpty(), focused.textSelectionStart, focused.textSelectionEnd, text)
        val args = Bundle().apply { putCharSequence(AccessibilityNodeInfo.ACTION_ARGUMENT_SET_TEXT_CHARSEQUENCE, replacement) }
        if (focused.performAction(AccessibilityNodeInfo.ACTION_SET_TEXT, args)) {
            val caret =
                (
                    minOf(
                        focused.textSelectionStart,
                        focused.textSelectionEnd,
                    ).coerceAtLeast(0) + text.length
                ).coerceAtMost(replacement.length)
            focused.performAction(
                AccessibilityNodeInfo.ACTION_SET_SELECTION,
                Bundle().apply {
                    putInt(AccessibilityNodeInfo.ACTION_ARGUMENT_SELECTION_START_INT, caret)
                    putInt(AccessibilityNodeInfo.ACTION_ARGUMENT_SELECTION_END_INT, caret)
                },
            )
        }
    }

    private fun triggerSystemAction(action: RemoteSystemAction) {
        val code =
            when (action) {
                RemoteSystemAction.Back -> GLOBAL_ACTION_BACK
                RemoteSystemAction.Home -> GLOBAL_ACTION_HOME
                RemoteSystemAction.Recents -> GLOBAL_ACTION_RECENTS
                RemoteSystemAction.CtrlAltDel -> return
            }
        performGlobalAction(code)
    }

    companion object {
        private val ownerHandler = Handler(Looper.getMainLooper())
        private var sharedInput: AndroidInputOwner? = null

        @Volatile private var nativeInputHealthy = true

        @Volatile
        var instance: AnkiAccessibilityService? = null
            private set

        val inputReady: Boolean get() = instance != null && nativeInputHealthy

        fun releaseOwnedInput() {
            ownerHandler.post {
                instance?.releaseEditorKeys()
                sharedInput?.queue?.release()
            }
        }

        fun onDisplayGeometryChanged() {
            ownerHandler.post { sharedInput?.queue?.geometryChanged() }
        }

        suspend fun awaitNativeInputRelease(): Unit =
            suspendCancellableCoroutine { continuation ->
                ownerHandler.post {
                    instance?.releaseEditorKeys()
                    val queue = sharedInput?.queue
                    android.util.Log.i("AnkiDeskInput", "release requested uptime=${SystemClock.uptimeMillis()}")
                    if (queue == null) {
                        if (continuation.isActive) continuation.resume(Unit)
                    } else {
                        queue.release { completed ->
                            android.util.Log.i("AnkiDeskInput", "release completed=$completed uptime=${SystemClock.uptimeMillis()}")
                            if (continuation.isActive) {
                                if (completed) {
                                    continuation.resume(Unit)
                                } else {
                                    continuation.resumeWithException(
                                        IllegalStateException("Native input completion unavailable; remote input quarantined"),
                                    )
                                }
                            }
                        }
                    }
                }
            }
    }
}
