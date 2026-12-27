package io.github.ankidesk.webrtc

import android.content.Context
import android.graphics.Matrix
import android.graphics.SurfaceTexture
import android.util.Log
import android.view.TextureView
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.remember
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.viewinterop.AndroidView
import org.webrtc.EglBase
import org.webrtc.EglRenderer
import org.webrtc.GlRectDrawer
import org.webrtc.VideoFrame
import org.webrtc.VideoSink
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger

private const val HALF_SCALE = 0.5f
private const val FRAME_LOG_INTERVAL = 60
private const val EGL_RELEASE_WAIT_MS = 500L

@Composable
actual fun VideoSurface(sink: RemoteVideoSink, modifier: Modifier, onVideoSizeChanged: (width: Int, height: Int) -> Unit) {
    val androidSink = sink as? AndroidRemoteVideoSink ?: return
    val context = LocalContext.current
    val view =
        remember(context, androidSink.eglContext) {
            WebRtcTextureView(context, androidSink.eglContext, onVideoSizeChanged)
        }

    DisposableEffect(view, androidSink.track) {
        runCatching { androidSink.track.addSink(view) }
        onDispose {
            runCatching { androidSink.track.removeSink(view) }
        }
    }

    DisposableEffect(view) {
        onDispose {
            view.releaseRenderer()
        }
    }

    AndroidView(factory = { view }, modifier = modifier)
}

private class WebRtcTextureView(context: Context, eglContext: EglBase.Context, private val onVideoSizeChanged: (Int, Int) -> Unit) :
    TextureView(context),
    TextureView.SurfaceTextureListener,
    VideoSink {
    private val eglRenderer = EglRenderer("AnkiDeskVideo")
    private val renderedFrames = AtomicInteger(0)
    private val released = AtomicBoolean(false)

    @Volatile
    private var videoWidth = 0

    @Volatile
    private var videoHeight = 0

    init {
        isOpaque = false
        eglRenderer.init(eglContext, EglBase.CONFIG_PLAIN, GlRectDrawer())
        surfaceTextureListener = this
        surfaceTexture?.let { existing ->
            if (isAvailable) {
                eglRenderer.createEglSurface(existing)
            }
        }
    }

    override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
        super.onSizeChanged(w, h, oldw, oldh)
        applyAspectFitTransform()
    }

    override fun onSurfaceTextureAvailable(surface: SurfaceTexture, width: Int, height: Int) {
        if (!released.get()) {
            eglRenderer.createEglSurface(surface)
            applyAspectFitTransform()
        }
    }

    override fun onSurfaceTextureSizeChanged(surface: SurfaceTexture, width: Int, height: Int) {
        applyAspectFitTransform()
    }

    override fun onSurfaceTextureDestroyed(surface: SurfaceTexture): Boolean {
        if (!released.get()) {
            val latch = CountDownLatch(1)
            eglRenderer.releaseEglSurface { latch.countDown() }
            runCatching { latch.await(EGL_RELEASE_WAIT_MS, TimeUnit.MILLISECONDS) }
        }
        return true
    }

    override fun onSurfaceTextureUpdated(surface: SurfaceTexture) = Unit

    override fun onFrame(frame: VideoFrame) {
        val w = frame.rotatedWidth
        val h = frame.rotatedHeight
        val sizeChanged = w != videoWidth || h != videoHeight
        if (w > 0 && h > 0 && sizeChanged) {
            videoWidth = w
            videoHeight = h
            Log.w("AnkiDeskVideo", "TextureView resolution ${w}x$h (rot=${frame.rotation})")
            post {
                applyAspectFitTransform()
                onVideoSizeChanged(w, h)
            }
        }
        val n = renderedFrames.incrementAndGet()
        if (n == 1 || n % FRAME_LOG_INTERVAL == 0) {
            Log.w("AnkiDeskVideo", "TextureView rendering frame #$n (${w}x$h)")
        }
        eglRenderer.onFrame(frame)
    }

    fun releaseRenderer() {
        if (released.compareAndSet(false, true)) {
            runCatching { eglRenderer.release() }
        }
    }

    private fun applyAspectFitTransform() {
        val vw = width
        val vh = height
        val fw = videoWidth
        val fh = videoHeight
        val viewReady = vw > 0 && vh > 0
        val frameReady = fw > 0 && fh > 0
        if (!viewReady || !frameReady) return
        val viewRatio = vw.toFloat() / vh.toFloat()
        val videoRatio = fw.toFloat() / fh.toFloat()
        val scaleX = if (videoRatio > viewRatio) 1f else videoRatio / viewRatio
        val scaleY = if (videoRatio > viewRatio) viewRatio / videoRatio else 1f
        val matrix = Matrix().apply { setScale(scaleX, scaleY, vw * HALF_SCALE, vh * HALF_SCALE) }
        setTransform(matrix)
    }
}
