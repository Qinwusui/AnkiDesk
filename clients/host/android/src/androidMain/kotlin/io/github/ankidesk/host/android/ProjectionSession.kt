package io.github.ankidesk.host.android

import android.hardware.display.DisplayManager
import android.hardware.display.VirtualDisplay
import android.media.projection.MediaProjection
import android.os.Handler
import android.util.Log
import android.view.Surface
import org.webrtc.EglBase
import org.webrtc.PeerConnectionFactory
import org.webrtc.SurfaceTextureHelper
import org.webrtc.VideoSource
import org.webrtc.VideoTrack

private const val DISPLAY_DPI = 400
private const val CAPTURE_TAG = "AnkiDeskCapture"

/** Owned by AnkiCaptureOwner. A consent owns one display, not a permanently running encoder or texture thread. */
internal class ProjectionSession private constructor(
    private val projection: MediaProjection,
    private val callback: MediaProjection.Callback,
    private val display: VirtualDisplay,
    private var size: Pair<Int, Int>,
) : AutoCloseable {
    private var helper: SurfaceTextureHelper? = null
    private var source: VideoSource? = null
    private var surface: Surface? = null
    private var users = 0
    private var frameRate = 0

    fun attach(factory: PeerConnectionFactory, egl: EglBase.Context, fps: Int): VideoTrack {
        if (users == 0) {
            val texture = checkNotNull(SurfaceTextureHelper.create("AnkiScreenCapture", egl))
            helper = texture
            val video = factory.createVideoSource(true)
            source = video
            frameRate = fps
            configureSize()
            val observer = video.capturerObserver
            observer.onCapturerStarted(true)
            texture.startListening { frame -> observer.onFrameCaptured(frame) }
            surface = Surface(texture.surfaceTexture)
            display.surface = surface
            Log.i(CAPTURE_TAG, "Attached ${size.first}x${size.second}")
        }
        val track = factory.createVideoTrack("ankidesk-android-screen", checkNotNull(source))
        users++
        return track
    }

    fun detach() {
        check(users > 0)
        if (--users == 0) {
            display.surface = null
            releaseFrames()
            Log.i(CAPTURE_TAG, "Idle: detached surface")
        }
    }

    fun resize(next: Pair<Int, Int>) {
        if (next == size) return
        size = next
        configureSize()
        display.resize(size.first, size.second, DISPLAY_DPI)
        Log.i(CAPTURE_TAG, "Resized ${size.first}x${size.second} active=${users > 0}")
    }

    private fun configureSize() {
        helper?.setTextureSize(size.first, size.second)
        source?.adaptOutputFormat(size.first, size.second, frameRate)
    }

    private fun releaseFrames() {
        runCatching { surface?.release() }
        runCatching { helper?.stopListening() }
        runCatching { source?.capturerObserver?.onCapturerStopped() }
        runCatching { source?.dispose() }
        runCatching { helper?.dispose() }
        surface = null
        helper = null
        source = null
    }

    override fun close() {
        runCatching { projection.unregisterCallback(callback) }
        runCatching { display.release() }
        releaseFrames()
        runCatching { projection.stop() }
    }

    companion object {
        fun open(
            projection: MediaProjection,
            callback: MediaProjection.Callback,
            worker: Handler,
            size: Pair<Int, Int>,
        ): ProjectionSession {
            var display: VirtualDisplay? = null
            try {
                projection.registerCallback(callback, worker)
                display =
                    checkNotNull(
                        projection.createVirtualDisplay(
                            "AnkiDesk",
                            size.first,
                            size.second,
                            DISPLAY_DPI,
                            DisplayManager.VIRTUAL_DISPLAY_FLAG_AUTO_MIRROR,
                            null,
                            null,
                            worker,
                        ),
                    )
                return ProjectionSession(projection, callback, display, size)
            } finally {
                if (display == null) {
                    runCatching { projection.unregisterCallback(callback) }
                    runCatching { projection.stop() }
                }
            }
        }
    }
}
