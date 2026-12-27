package io.github.ankidesk.host.android

import android.app.Activity
import android.content.Context
import android.content.Intent
import android.hardware.display.DisplayManager
import android.media.projection.MediaProjection
import android.media.projection.MediaProjectionManager
import android.os.Handler
import android.os.HandlerThread
import android.os.Looper
import android.os.SystemClock
import android.util.Log
import android.view.Display
import org.webrtc.EglBase
import org.webrtc.PeerConnectionFactory
import org.webrtc.VideoTrack
import io.github.ankidesk.domain.session.PeerCapabilities
import io.github.ankidesk.domain.session.RemoteInputCommand
import io.github.ankidesk.host.core.HostPlatformAdapter
import io.github.ankidesk.webrtc.AndroidScreenCaptureBridge
import io.github.ankidesk.webrtc.AndroidScreenTrackProvider
import io.github.ankidesk.webrtc.LocalVideoTrackHandle
import java.util.concurrent.FutureTask
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean

internal object AndroidHostState {
    @Volatile
    var foregroundRunning: Boolean = false
        private set

    @Volatile
    var onAvailabilityUpdated: (() -> Unit)? = null

    fun onForegroundStarted() {
        foregroundRunning = true
        onAvailabilityUpdated?.invoke()
    }

    fun onForegroundStopped() {
        foregroundRunning = false
        onAvailabilityUpdated?.invoke()
    }

    fun notifyAvailabilityChanged() {
        onAvailabilityUpdated?.invoke()
    }
}

/** Process-owned capture worker. Never stop a capturer while holding a monitor needed by its helper callback. */
@Suppress("TooManyFunctions") // Platform host contract, permissions, and worker-owned capture lifetime.
class AndroidHostPlatformAdapter(context: Context) :
    HostPlatformAdapter,
    AndroidScreenTrackProvider {
    private val appContext = context.applicationContext
    private val worker = Handler(HandlerThread("AnkiCaptureOwner").apply { start() }.looper)
    private val grants = ProjectionGrant<Intent>()

    @Volatile private var captureReady = false
    private var projection: ProjectionSession? = null
    private var captureGeometry: AndroidDisplayGeometry? = null
    private val refreshGeometry = Runnable { resizeCapture() }

    init {
        AndroidScreenCaptureBridge.provider = this
        appContext.getSystemService(DisplayManager::class.java).registerDisplayListener(
            object : DisplayManager.DisplayListener {
                override fun onDisplayAdded(displayId: Int) = Unit

                override fun onDisplayRemoved(displayId: Int) = Unit

                override fun onDisplayChanged(displayId: Int) {
                    if (displayId == Display.DEFAULT_DISPLAY) {
                        resizeCapture()
                        // Display.getRealSize may still report the old orientation during the callback.
                        worker.removeCallbacks(refreshGeometry)
                        worker.postDelayed(refreshGeometry, 300L)
                    }
                }
            },
            worker,
        )
    }

    fun setMediaProjectionGrant(resultCode: Int, data: Intent?) {
        if (resultCode != Activity.RESULT_OK || data == null) return
        // Foreground start is initiated while the consenting Activity is still visible.
        AnkiHostForegroundService.start(appContext)
        worker.post {
            grants.revoke(grants.generation)
            captureReady = false
            releaseCapturePipeline()
            captureReady = grants.prepare(data) { startProjection(data, grants.generation) }
            if (!captureReady) AnkiHostForegroundService.stop(appContext)
            AndroidHostState.notifyAvailabilityChanged()
        }
    }

    fun setAvailabilityListener(listener: () -> Unit) {
        AndroidHostState.onAvailabilityUpdated = listener
    }

    override fun capabilities(): PeerCapabilities {
        val geometry = AndroidDisplayGeometry.read(appContext)
        return PeerCapabilities(
            screenCapture = isScreenCaptureReady(),
            pointerInput = isInputReady(),
            keyboardInput = android.os.Build.VERSION.SDK_INT >= 33 && isInputReady(),
            touchInput = isInputReady(),
            textInput = isInputReady(),
            systemActions = isInputReady(),
            displayWidth = geometry.width,
            displayHeight = geometry.height,
            videoCodecs = listOf("H264", "VP8"),
        )
    }

    override fun isScreenCaptureReady(): Boolean = captureReady

    override fun isInputReady(): Boolean = AnkiAccessibilityService.inputReady

    override fun prepareHost(): Boolean {
        if (!captureReady) return false
        AnkiHostForegroundService.start(appContext)
        return true
    }

    override fun stopHost() {
        onWorker {
            stopProjection(grants.generation)
        }
    }

    override fun injectInput(command: RemoteInputCommand) {
        AnkiAccessibilityService.instance?.handleInput(command)
    }

    override fun releaseInput() {
        AnkiAccessibilityService.releaseOwnedInput()
    }

    override suspend fun awaitInputRelease() = AnkiAccessibilityService.awaitNativeInputRelease()

    // Consume each consent immediately, even with no guest. Android 14+ forbids recreating
    // a virtual display with the same projection, so idle sessions keep only a detached display.
    private fun startProjection(data: Intent, generation: Long): Boolean {
        if (!waitForForegroundService()) return false
        val callback =
            object : MediaProjection.Callback() {
                override fun onStop() = stopProjection(generation)

                override fun onCapturedContentResize(width: Int, height: Int) {
                    if (grants.generation == generation && width > 0 && height > 0) {
                        resizeCapture(AndroidDisplayGeometry(width, height, AndroidDisplayGeometry.read(appContext).rotation))
                    }
                }
            }
        return runCatching {
            val geometry = AndroidDisplayGeometry.read(appContext)
            val manager = appContext.getSystemService(MediaProjectionManager::class.java)
            val token = checkNotNull(manager.getMediaProjection(Activity.RESULT_OK, data))
            projection = ProjectionSession.open(token, callback, worker, geometry.captureSize())
            captureGeometry = geometry
        }.onFailure { Log.w("AnkiDeskCapture", "Projection failed; fresh consent required", it) }.isSuccess
    }

    private fun stopProjection(generation: Long) {
        if (!grants.revoke(generation)) return
        captureReady = false
        releaseCapturePipeline()
        AnkiHostForegroundService.stop(appContext)
        AndroidHostState.notifyAvailabilityChanged()
    }

    override fun createScreenVideoTrack(
        factory: PeerConnectionFactory,
        eglContext: EglBase.Context,
        fps: Int,
    ): Pair<VideoTrack, LocalVideoTrackHandle>? =
        onWorker {
            val owner = projection ?: return@onWorker null
            if (!captureReady || !AndroidHostState.foregroundRunning) return@onWorker null
            val track =
                runCatching {
                    owner.resize(AndroidDisplayGeometry.read(appContext).captureSize())
                    owner.attach(factory, eglContext, fps)
                }.getOrElse {
                    Log.w("AnkiDeskCapture", "Could not attach screen surface", it)
                    stopProjection(grants.generation)
                    return@onWorker null
                }
            track to
                object : LocalVideoTrackHandle {
                    private val disposed = AtomicBoolean(false)

                    override fun dispose() {
                        if (!disposed.compareAndSet(false, true)) return
                        onWorker {
                            runCatching { track.dispose() }
                            // A delayed close from a replaced grant cannot pause its successor.
                            if (projection === owner) {
                                runCatching { owner.detach() }.onFailure { stopProjection(grants.generation) }
                            }
                        }
                    }
                }
        }

    private fun resizeCapture(geometry: AndroidDisplayGeometry = AndroidDisplayGeometry.read(appContext)) {
        if (geometry != captureGeometry) {
            AnkiAccessibilityService.onDisplayGeometryChanged()
            captureGeometry = geometry
        }
        runCatching { projection?.resize(geometry.captureSize()) }.onFailure { stopProjection(grants.generation) }
    }

    private fun releaseCapturePipeline() {
        worker.removeCallbacks(refreshGeometry)
        val previous = projection
        projection = null
        captureGeometry = null
        previous?.close()
    }

    private fun waitForForegroundService(): Boolean {
        val deadline = SystemClock.uptimeMillis() + 3_000
        while (!AndroidHostState.foregroundRunning && SystemClock.uptimeMillis() < deadline) Thread.sleep(20)
        return AndroidHostState.foregroundRunning
    }

    private fun <T> onWorker(action: () -> T): T {
        if (Looper.myLooper() == worker.looper) return action()
        val task = FutureTask(action)
        check(worker.post(task))
        return task.get(10, TimeUnit.SECONDS)
    }
}
