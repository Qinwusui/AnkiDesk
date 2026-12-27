package io.github.ankidesk

import android.content.pm.ActivityInfo
import android.os.Build
import android.os.Bundle
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.View
import android.view.WindowManager
import androidx.activity.ComponentActivity
import androidx.activity.OnBackPressedCallback
import androidx.activity.compose.setContent
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.ime
import androidx.compose.foundation.layout.size
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.unit.dp
import androidx.compose.ui.viewinterop.AndroidView
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.launch
import io.github.ankidesk.domain.session.RemoteMouseButton
import io.github.ankidesk.domain.session.RemoteSessionPhase
import io.github.ankidesk.ui.app.AndroidAppContext
import io.github.ankidesk.ui.app.AndroidProcessRuntime
import io.github.ankidesk.ui.app.CapturedPointerSink
import io.github.ankidesk.ui.app.SessionHostApp

private const val POINTER_CAPTURE_SCALE = 0.0012f
private const val POINTER_SCROLL_DIVISOR = 1f

/** Dedicated edge-to-edge immersive activity hosting the active remote-control session. */
class SessionActivity : ComponentActivity() {
    private val activityScope = CoroutineScope(SupervisorJob() + Dispatchers.Default)
    private var foregroundTick by mutableIntStateOf(0)
    private var backMenuToggleTick by mutableIntStateOf(0)
    private var pointerCaptureEnabled by mutableStateOf(false)
    private var captureViewRef: View? = null
    private var capturedPointerSink: CapturedPointerSink? = null

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        AndroidAppContext.init(applicationContext)
        val graph = AndroidProcessRuntime.graph
        configureImmersiveWindow()
        applyOrientation(graph.clientPreferences.orientationLock)
        onBackPressedDispatcher.addCallback(
            this,
            object : OnBackPressedCallback(true) {
                override fun handleOnBackPressed() {
                    val phase = graph.observeRemoteSession().value.phase
                    if (phase == RemoteSessionPhase.Active) {
                        backMenuToggleTick++
                    } else {
                        activityScope.launch { runCatching { graph.disconnectRemoteSession() } }
                        finish()
                    }
                }
            },
        )
        setContent {
            val remote by graph.observeRemoteSession().collectAsState()
            var orientationLock by remember { mutableStateOf(graph.clientPreferences.orientationLock) }
            LaunchedEffect(remote.phase, remote.peerDeviceName, remote.peerDeviceId) {
                SessionForegroundService.update(applicationContext, remote)
                if (remote.phase == RemoteSessionPhase.Idle) finish()
            }
            val imeVisible = WindowInsets.ime.getBottom(LocalDensity.current) > 0
            var wasImeVisible by remember { mutableStateOf(false) }
            LaunchedEffect(imeVisible) {
                if (imeVisible) {
                    wasImeVisible = true
                } else if (wasImeVisible) {
                    wasImeVisible = false
                    applyImmersiveInsets()
                }
            }
            LaunchedEffect(orientationLock) {
                applyOrientation(orientationLock)
            }
            LaunchedEffect(pointerCaptureEnabled, remote.phase) {
                if (remote.phase != RemoteSessionPhase.Active) {
                    pointerCaptureEnabled = false
                    releasePointerCaptureIfHeld()
                } else if (pointerCaptureEnabled) {
                    requestPointerCaptureIfAvailable()
                } else {
                    releasePointerCaptureIfHeld()
                }
            }
            Box(Modifier.fillMaxSize()) {
                SessionHostApp(
                    graph = graph,
                    foregroundTick = foregroundTick,
                    orientationLock = orientationLock,
                    onOrientationLockChanged = { next ->
                        graph.clientPreferences.orientationLock = next
                        orientationLock = next
                    },
                    pointerCaptureEnabled = pointerCaptureEnabled,
                    onTogglePointerCapture = { pointerCaptureEnabled = it },
                    bindCapturedPointerSink = { sink -> capturedPointerSink = sink },
                    backMenuToggleTick = backMenuToggleTick,
                )
                AndroidView(
                    modifier = Modifier.size(1.dp),
                    factory = { ctx ->
                        View(ctx).apply {
                            isFocusable = true
                            isFocusableInTouchMode = true
                            setOnCapturedPointerListener { view, event ->
                                handleCapturedPointer(event)
                                if (event.actionMasked == MotionEvent.ACTION_BUTTON_PRESS ||
                                    event.actionMasked == MotionEvent.ACTION_BUTTON_RELEASE
                                ) {
                                    view.requestFocus()
                                }
                                true
                            }
                            captureViewRef = this
                        }
                    },
                    onRelease = { view ->
                        if (captureViewRef === view) captureViewRef = null
                    },
                )
            }
        }
    }

    override fun onResume() {
        super.onResume()
        foregroundTick++
        applyImmersiveInsets()
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (hasFocus) {
            applyImmersiveInsets()
        } else if (pointerCaptureEnabled) {
            pointerCaptureEnabled = false
            releasePointerCaptureIfHeld()
        }
    }

    override fun dispatchKeyEvent(event: KeyEvent): Boolean {
        if (event.keyCode == KeyEvent.KEYCODE_BACK && (event.source and InputDevice.SOURCE_MOUSE) == InputDevice.SOURCE_MOUSE) {
            return true
        }
        val active = AndroidProcessRuntime.graph.observeRemoteSession().value.phase == RemoteSessionPhase.Active
        if (event.keyCode == KeyEvent.KEYCODE_ESCAPE && active) {
            if (pointerCaptureEnabled && event.action == KeyEvent.ACTION_DOWN) {
                pointerCaptureEnabled = false
                releasePointerCaptureIfHeld()
                return true
            }
            return super.dispatchKeyEvent(event)
        }
        return super.dispatchKeyEvent(event)
    }

    override fun onDestroy() {
        capturedPointerSink = null
        releasePointerCaptureIfHeld()
        activityScope.cancel()
        super.onDestroy()
    }

    private fun configureImmersiveWindow() {
        WindowCompat.setDecorFitsSystemWindows(window, false)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            window.attributes =
                window.attributes.apply {
                    layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES
                }
        }
        applyImmersiveInsets()
    }

    private fun applyImmersiveInsets() {
        val controller = WindowInsetsControllerCompat(window, window.decorView)
        controller.systemBarsBehavior = WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
        controller.hide(WindowInsetsCompat.Type.systemBars())
    }

    private fun applyOrientation(mode: String) {
        requestedOrientation =
            when (mode) {
                "landscape" -> ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE
                "portrait" -> ActivityInfo.SCREEN_ORIENTATION_PORTRAIT
                "sensor" -> ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED
                else -> ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
            }
    }

    private fun requestPointerCaptureIfAvailable() {
        val view = captureViewRef ?: return
        view.requestFocus()
        view.requestPointerCapture()
    }

    private fun releasePointerCaptureIfHeld() {
        val view = captureViewRef ?: return
        if (view.hasPointerCapture()) view.releasePointerCapture()
    }

    private fun handleCapturedPointer(event: MotionEvent) {
        val sink = capturedPointerSink ?: return
        when (event.actionMasked) {
            MotionEvent.ACTION_MOVE -> {
                val dx = event.x * POINTER_CAPTURE_SCALE
                val dy = event.y * POINTER_CAPTURE_SCALE
                if (dx != 0f || dy != 0f) sink.move(dx, dy)
            }

            MotionEvent.ACTION_BUTTON_PRESS, MotionEvent.ACTION_BUTTON_RELEASE -> {
                val down = event.actionMasked == MotionEvent.ACTION_BUTTON_PRESS
                val btn =
                    when (event.actionButton) {
                        MotionEvent.BUTTON_SECONDARY -> RemoteMouseButton.Right
                        MotionEvent.BUTTON_TERTIARY -> RemoteMouseButton.Middle
                        else -> RemoteMouseButton.Left
                    }
                sink.button(btn, down)
            }

            MotionEvent.ACTION_SCROLL -> {
                val sx = event.getAxisValue(MotionEvent.AXIS_HSCROLL) / POINTER_SCROLL_DIVISOR
                val sy = event.getAxisValue(MotionEvent.AXIS_VSCROLL) / POINTER_SCROLL_DIVISOR
                if (sx != 0f || sy != 0f) sink.scroll(sx, sy)
            }
        }
    }
}
