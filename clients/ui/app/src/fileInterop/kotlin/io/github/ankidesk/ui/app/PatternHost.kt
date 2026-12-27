package io.github.ankidesk.ui.app

import org.webrtc.EglBase
import org.webrtc.JavaI420Buffer
import org.webrtc.PeerConnectionFactory
import org.webrtc.VideoFrame
import org.webrtc.VideoTrack
import io.github.ankidesk.domain.session.PeerCapabilities
import io.github.ankidesk.domain.session.RemoteInputCommand
import io.github.ankidesk.host.core.HostPlatformAdapter
import io.github.ankidesk.webrtc.AndroidScreenTrackProvider
import io.github.ankidesk.webrtc.LocalVideoTrackHandle
import java.util.concurrent.Executors
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger

/** Debug only: memory-backed frames, no MediaProjection, accessibility or input services. */
internal class PatternHost(
    private val expected: List<RemoteInputCommand>,
    private val navigation: Boolean,
) : HostPlatformAdapter, AndroidScreenTrackProvider {
    private val enabled = AtomicBoolean(false)
    private val reliable = expected.filterNot { it is RemoteInputCommand.MovePointer }
    private val pointer = expected.filterIsInstance<RemoteInputCommand.MovePointer>()
    private var moves = 0
    private var received = 0
    val valid = AtomicBoolean(false)
    val invalid = AtomicBoolean(false)
    val frames = AtomicInteger(0)

    override fun capabilities() = PeerCapabilities(
        screenCapture = true, pointerInput = true, keyboardInput = true, textInput = true,
        systemActions = navigation, displayWidth = WIDTH, displayHeight = HEIGHT,
    )
    override fun isScreenCaptureReady() = enabled.get()
    override fun isInputReady() = enabled.get()
    override fun prepareHost(): Boolean { enabled.set(true); return true }
    override fun stopHost() { enabled.set(false) }

    @Synchronized
    override fun injectInput(command: RemoteInputCommand) {
        if (!enabled.get()) { invalid.set(true); return }
        if (command is RemoteInputCommand.MovePointer) {
            val i = pointer.indexOf(command)
            if (i < 0) invalid.set(true) else moves = moves or (1 shl i)
        } else if (received < reliable.size && reliable[received] == command) {
            received++
        } else invalid.set(true)
        valid.set(!invalid.get() && moves == 3 && received == reliable.size)
    }

    override fun createScreenVideoTrack(factory: PeerConnectionFactory, eglContext: EglBase.Context, fps: Int): Pair<VideoTrack, LocalVideoTrackHandle> {
        check(enabled.get())
        val source = factory.createVideoSource(true)
        val track = factory.createVideoTrack("synthetic-android", source)
        val runner = Executors.newSingleThreadScheduledExecutor()
        val guard = Any()
        val stopped = AtomicBoolean(false)
        val luma = ByteArray(WIDTH*HEIGHT) { 106 }
        val chroma = ByteArray(WIDTH*HEIGHT/4) { 128.toByte() }
        source.capturerObserver.onCapturerStarted(true)
        runner.scheduleAtFixedRate({
            synchronized(guard) {
                if (!stopped.get() && enabled.get()) {
                    val i = frames.incrementAndGet()
                    val buf = JavaI420Buffer.allocate(WIDTH, HEIGHT)
                    val frame = VideoFrame(buf, 0, System.nanoTime())
                    try {
                        for (row in 0 until 80) {
                            luma.fill((48+16*(i%10)).toByte(),row*WIDTH,row*WIDTH+80)
                        }
                        buf.dataY.put(luma)
                        buf.dataU.put(chroma)
                        buf.dataV.put(chroma)
                        source.capturerObserver.onFrameCaptured(frame)
                    } finally { frame.release() }
                }
            }
        },0,1000L/fps.coerceIn(1,30),TimeUnit.MILLISECONDS)
        return track to object : LocalVideoTrackHandle {
            override fun dispose() {
                if (!stopped.compareAndSet(false,true)) return
                runner.shutdownNow()
                synchronized(guard) {
                    source.capturerObserver.onCapturerStopped()
                    track.dispose()
                    source.dispose()
                }
            }
        }
    }

    private companion object {
        const val WIDTH = 1920
        const val HEIGHT = 1080
    }
}
