package io.github.ankidesk.session

import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.Job
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.withContext
import okio.ByteString
import io.github.ankidesk.domain.session.ConnectionPasswordKind
import io.github.ankidesk.domain.session.ConnectionPasswordResult
import io.github.ankidesk.domain.session.VideoQualityPreset
import io.github.ankidesk.webrtc.AnkiDataChannel
import io.github.ankidesk.webrtc.AnkiPeerConnection
import io.github.ankidesk.webrtc.RemoteVideoSink

internal class ControllerRequest(
    val deviceId: String,
    val deviceName: String,
    var password: String,
    val forceRelay: Boolean,
    val onPasswordResult: ((ConnectionPasswordResult, String) -> Unit)? = null,
    val passwordKind: ConnectionPasswordKind = ConnectionPasswordKind.Permanent,
    val displays: Int = 1,
    val connectCode: String = "",
    val qualityPreset: VideoQualityPreset = VideoQualityPreset.Smart,
    val autoDisplays: Boolean = true,
    val usedSavedPassword: Boolean = false,
) {
    var job: Job? = null
    var attempt: ControllerAttempt? = null
    var lastAttempt: ControllerAttempt? = null
    var recovery: RecoveryWindow? = null
    var relayRetried = false
    var preferRelay = forceRelay
    var established = false
    var temporaryResume: TemporaryResumeProof? = null
    val terminal = CompletableDeferred<AttemptFailure>()

    fun retryTarget() =
        ControllerRequest(
            deviceId,
            deviceName,
            password,
            forceRelay,
            onPasswordResult,
            passwordKind,
            displays,
            connectCode,
            qualityPreset,
            autoDisplays,
            usedSavedPassword,
        ).also {
            it.temporaryResume = temporaryResume?.copy()
        }

    fun cancel() {
        password = ""
        temporaryResume?.secret?.fill(0)
        temporaryResume = null
        recovery?.cancel()
        job?.cancel()
        attempt?.close()
    }
}

internal class TemporaryResumeProof(val sessionId: String, val secret: ByteArray) {
    fun copy() = TemporaryResumeProof(sessionId, secret.copyOf())
}

internal class RecoveryWindow {
    val expired = CompletableDeferred<Unit>()
    var job: Job? = null

    fun cancel() {
        job?.cancel()
    }
}

internal val REQUIRED_SESSION_CHANNELS = setOf("control", "input", "pointer")

internal class ControllerAttempt(val sessionId: String, displayCount: Int = 1) {
    var displays: DisplaySelection? = if (displayCount == 1) null else DisplaySelection(displayCount)
    val singleDisplayInputEpoch = MutableStateFlow(ByteString.EMPTY)
    var canRequestRelay = false
    var relay: RelayLease? = null
    var transportConnecting = false
    @kotlin.concurrent.Volatile
    var usingRelay = false
    @kotlin.concurrent.Volatile
    var directConfirmed = false
    var peer: AnkiPeerConnection? = null
    var control: AnkiDataChannel? = null
    var input: AnkiDataChannel? = null
    var pointer: AnkiDataChannel? = null
    var sink: RemoteVideoSink? = null
    var pointerSequence = 0L
    val failedInputWrite = CompletableDeferred<Unit>()
    private val closed = MutableStateFlow(false)
    private val ending = MutableStateFlow(false)
    private val ended = CompletableDeferred<Unit>()

    suspend fun endSignaling(sendEnd: suspend (String) -> Unit) =
        withContext(NonCancellable) {
            if (ending.compareAndSet(false, true)) {
                try {
                    sendEnd(sessionId)
                } finally {
                    ended.complete(Unit)
                }
            } else {
                ended.await()
            }
        }

    fun wrapSingleDisplayInput(bytes: ByteArray): ByteArray {
        val epoch = singleDisplayInputEpoch.value
        return if (epoch.size == 0) bytes else byteArrayOf(0) + epoch.toByteArray() + bytes
    }

    fun close() {
        if (!closed.compareAndSet(false, true)) return
        listOfNotNull(control, input, pointer).forEach { runCatching { it.close() } }
        displays?.close()
        runCatching { sink?.release() }
        runCatching { peer?.close() }
    }
}
