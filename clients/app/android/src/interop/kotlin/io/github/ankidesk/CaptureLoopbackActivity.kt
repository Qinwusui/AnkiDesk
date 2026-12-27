package io.github.ankidesk

import android.app.Activity
import android.content.Intent
import android.graphics.Color
import android.media.projection.MediaProjectionConfig
import android.media.projection.MediaProjectionManager
import android.os.Build
import android.os.Bundle
import android.os.Debug
import android.os.SystemClock
import android.util.Log
import android.view.WindowManager
import android.widget.TextView
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.filterIsInstance
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch
import kotlinx.coroutines.withTimeout
import io.github.ankidesk.domain.session.SignalingSdpType
import io.github.ankidesk.host.android.AndroidHostPlatformAdapter
import io.github.ankidesk.webrtc.AndroidRemoteVideoSink
import io.github.ankidesk.webrtc.AndroidWebRtcEngine
import io.github.ankidesk.webrtc.AnkiPeerConnection
import io.github.ankidesk.webrtc.PeerEvent

/** Isolated debug APK only. No server, credentials, saved pixels or external peer. */
@Suppress("DEPRECATION", "MagicNumber") // Isolated fixture timings, colors and memory bounds.
class CaptureLoopbackActivity : Activity() {
    private val scope = CoroutineScope(Dispatchers.Default + SupervisorJob())
    private val adapter by lazy { AndroidHostPlatformAdapter(applicationContext) }
    private lateinit var label: TextView

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        check(packageName.endsWith(".interop"))
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        label =
            TextView(this).apply {
                text = "AnkiDesk local WebRTC test"
                textSize = 24f
                setTextColor(Color.WHITE)
            }
        setContentView(label)
        val manager = getSystemService(MediaProjectionManager::class.java)
        val request =
            if (Build.VERSION.SDK_INT >= 34) {
                manager.createScreenCaptureIntent(MediaProjectionConfig.createConfigForDefaultDisplay())
            } else {
                manager.createScreenCaptureIntent()
            }
        startActivityForResult(request, 1)
    }

    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode != 1 || resultCode != RESULT_OK || data == null) return finish()
        val duration = intent.getIntExtra("seconds", 1800).coerceIn(10, 3600)
        adapter.setMediaProjectionGrant(resultCode, data)
        scope.launch {
            var tick = 0
            while (true) {
                val n = tick++
                runOnUiThread {
                    label.text = "AnkiDesk local WebRTC test $n"
                    label.setBackgroundColor(Color.rgb(n % 180, 60, 128))
                }
                delay(100)
            }
        }
        scope.launch {
            runCatching { exercise(duration) }
                .onSuccess { Log.i(TAG, "PASS $duration seconds + reconnect") }
                .onFailure { Log.e(TAG, "FAIL", it) }
            runOnUiThread { finish() }
        }
    }

    private suspend fun exercise(seconds: Int) {
        val engine = AndroidWebRtcEngine(applicationContext)
        try {
            withTimeout(10_000) { while (!adapter.isScreenCaptureReady()) delay(100) }
            idle()
            round(engine, 10)
            idle()
            round(engine, seconds)
            idle()
        } finally {
            adapter.stopHost()
            engine.dispose()
        }
        check(!adapter.isScreenCaptureReady())
    }

    private suspend fun idle() {
        delay(3000)
        check(adapter.isScreenCaptureReady())
        check(Thread.getAllStackTraces().keys.none { it.name == "AnkiScreenCapture" && it.isAlive })
        Log.i(TAG, "idle ready=true captureThreads=0 pssKiB=${Debug.getPss()}")
    }

    private suspend fun round(engine: AndroidWebRtcEngine, seconds: Int) =
        withTimeout((seconds + 60L) * 1000) {
            val host = engine.createPeerConnection(emptyList(), false)
            val guest = engine.createPeerConnection(emptyList(), false)
            val h = relay(host, guest)
            val g = relay(guest, host)
            try {
                guest.createDataChannel("control", true)
                negotiate(guest, host)
                host.events.filterIsInstance<PeerEvent.DataChannelOpened>().first()
                checkNotNull(host.attachScreenVideoTrack(30))
                negotiate(host, guest)
                val sink =
                    guest.events
                        .filterIsInstance<PeerEvent.RemoteVideoTrack>()
                        .first()
                        .sink as AndroidRemoteVideoSink
                try {
                    while (sink.frameCount.get() < 3) delay(100)
                    val start = SystemClock.elapsedRealtime()
                    val baseline = Debug.getPss()
                    var previous = 0
                    do {
                        delay(5000)
                        val elapsed = (SystemClock.elapsedRealtime() - start) / 1000
                        val frames = sink.frameCount.get()
                        val pss = Debug.getPss()
                        Log.i(TAG, "elapsed=${elapsed}s frames=$frames video=${sink.lastWidth.get()}x${sink.lastHeight.get()} pssKiB=$pss")
                        check(frames > previous && pss - baseline < 192 * 1024)
                        previous = frames
                    } while (elapsed < seconds)
                } finally {
                    sink.release()
                }
            } finally {
                h.cancel()
                g.cancel()
                host.close()
                guest.close()
            }
        }

    private fun CoroutineScope.relay(src: AnkiPeerConnection, dst: AnkiPeerConnection) =
        launch {
            src.events.filterIsInstance<PeerEvent.IceCandidateDiscovered>().collect {
                dst.addIceCandidate(it.candidate, it.sdpMid, it.sdpMLineIndex)
            }
        }

    private suspend fun negotiate(caller: AnkiPeerConnection, callee: AnkiPeerConnection) {
        val offer = caller.createOffer()
        caller.setLocalDescription(SignalingSdpType.Offer, offer)
        callee.setRemoteDescription(SignalingSdpType.Offer, offer)
        val answer = callee.createAnswer()
        callee.setLocalDescription(SignalingSdpType.Answer, answer)
        caller.setRemoteDescription(SignalingSdpType.Answer, answer)
    }

    override fun onDestroy() {
        scope.cancel()
        super.onDestroy()
    }

    companion object {
        private const val TAG = "AnkiCaptureSoak"
    }
}
