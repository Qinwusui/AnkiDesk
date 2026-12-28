package io.github.ankidesk.session

import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.NonCancellable
import kotlinx.coroutines.awaitCancellation
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import kotlinx.coroutines.withContext
import kotlinx.coroutines.withTimeoutOrNull
import io.github.ankidesk.domain.session.IceServerConfig
import io.github.ankidesk.domain.session.RelayAction
import io.github.ankidesk.domain.session.RelayState
import io.github.ankidesk.domain.session.RelayUpdate
import io.github.ankidesk.domain.session.SignalingService
import io.github.ankidesk.domain.session.relayElapsedRealtimeMillis
import io.github.ankidesk.webrtc.AnkiPeerConnection
import io.github.ankidesk.webrtc.PeerConnectionStatus
import kotlin.time.Clock

internal class RelayStoppedException(message: String) : Exception(message)

/** A lease belongs to exactly one accepted desktop and one grant. Never reacquires or resumes it. */
internal class RelayLease(
    private val sessionId: String,
    private val initial: RelayUpdate,
    private val closePeer: () -> Unit,
    private val elapsedMillis: () -> Long = ::relayElapsedRealtimeMillis,
    private val unixMillis: () -> Long = { Clock.System.now().toEpochMilliseconds() },
) {
    private class Deadline(val sequence: Long, val elapsed: Long, val unix: Long)
    private val deadline = MutableStateFlow<Deadline?>(null)
    private val stopped = MutableStateFlow(false)
    private val released = MutableStateFlow(false)
    private val installed = MutableStateFlow(false)
    private val rotationDeadline = MutableStateFlow<Long?>(null)
    private val updateLock = Mutex()
    private var nextSequence = 1L
    private var pendingSequence: Long? = null
    val maxTotalVideoBps get() = initial.maxTotalVideoBps

    fun start(): List<IceServerConfig> {
        if (initial.sessionId != sessionId || initial.sequence != 1L || initial.grantId.isBlank() ||
            initial.state != RelayState.Granted || !hasTurn(initial.iceServers) || !validFields(initial)
        ) stop("Invalid relay authorization")
        deadline.value = toDeadline(initial)
        ensureValid()
        installed.value = true
        return initial.iceServers
    }

    fun ensureValid() {
        val current = deadline.value
        if (stopped.value || current == null || elapsedMillis() >= current.elapsed || unixMillis() >= current.unix) {
            stop("Relay authorization expired or stopped")
        }
    }

    private fun stop(message: String): Nothing {
        if (stopped.compareAndSet(false, true)) closePeer()
        throw RelayStoppedException(message)
    }

    private fun validFields(update: RelayUpdate): Boolean =
        update.validForMs in 1..60_000 && update.expiresUnixMs > unixMillis() &&
            update.receivedElapsedMs <= elapsedMillis() && update.receivedElapsedMs >= 0 &&
            update.maxTotalVideoBps == 5_000_000

    private fun toDeadline(update: RelayUpdate) =
        Deadline(update.sequence, update.receivedElapsedMs + update.validForMs, update.expiresUnixMs)

    internal suspend fun apply(update: RelayUpdate, controller: Boolean, rotate: suspend (List<IceServerConfig>) -> Boolean) {
        if (update.sessionId != sessionId || stopped.value) return
        val observed = deadline.value ?: return
        // STOP cannot wait behind a suspended native rotation or renewal send.
        if (update.state == RelayState.Stop && update.grantId == initial.grantId && update.sequence >= observed.sequence) {
            stop("Relay authorization stopped by server")
        }
        updateLock.withLock {
            if (stopped.value) return
            val current = deadline.value ?: return
            if (update.state == RelayState.Denied) {
                // DENIED has no grant ID on the wire; only a response to our outstanding renewal can stop us.
                if (controller && update.sequence == pendingSequence && (update.grantId.isEmpty() || update.grantId == initial.grantId)) {
                    stop("Relay renewal denied by server")
                }
                return
            }
            if (update.grantId != initial.grantId || update.sequence < current.sequence) return
            if (update.state == RelayState.Stop) stop("Relay authorization stopped by server")
            if (update.state != RelayState.Granted || update.sequence <= current.sequence) return
            if (controller && update.sequence != pendingSequence) return
            ensureValid() // A late renewal must never resurrect an expired lease.
            if (!validFields(update) || update.maxTotalVideoBps != maxTotalVideoBps) return
            val next = toDeadline(update)
            if (elapsedMillis() >= next.elapsed) return
            // The independent watchdog continues enforcing the old deadline during native reconfiguration.
            if (update.iceServers.isNotEmpty() && (!hasTurn(update.iceServers) || !rotate(update.iceServers))) {
                stop("Relay credential rotation failed")
            }
            ensureValid()
            if (elapsedMillis() >= next.elapsed || unixMillis() >= next.unix) stop("Relay renewal expired")
            deadline.value = next
            nextSequence = maxOf(nextSequence, update.sequence)
            pendingSequence = null
        }
    }

    fun noteConnection(status: PeerConnectionStatus, usingRelay: Boolean) {
        if (status == PeerConnectionStatus.Connected) {
            if (!usingRelay) stop("Relay-only session selected a direct path")
            rotationDeadline.value = null
        }
    }

    suspend fun monitor(
        signaling: SignalingService,
        peer: AnkiPeerConnection,
        controller: Boolean,
        afterRotation: suspend () -> Unit = {},
    ): Nothing = coroutineScope {
        launch(start = CoroutineStart.UNDISPATCHED) {
            signaling.events.collect { event ->
                if (event is RelayUpdate && event.state == RelayState.Stop) apply(event, controller) { false }
            }
        }
        launch(start = CoroutineStart.UNDISPATCHED) {
            signaling.events.collect { event ->
                if (event is RelayUpdate && event.state != RelayState.Stop) apply(event, controller) {
                    rotationDeadline.value = elapsedMillis() + 25_000
                    if (!peer.updateRelayServers(it)) false else {
                        afterRotation()
                        true
                    }
                }
            }
        }
        launch(start = CoroutineStart.UNDISPATCHED) {
            while (true) {
                ensureValid()
                rotationDeadline.value?.let { if (elapsedMillis() >= it) stop("Relay rotation did not establish a relay path") }
                delay(100)
            }
        }
        if (controller) launch {
            while (true) {
                delay(20_000)
                renew(signaling)
            }
        }
        awaitCancellation()
    }

    internal suspend fun renew(signaling: SignalingService) = updateLock.withLock {
        ensureValid()
        if (pendingSequence == null && signaling.connected.value) {
            val sequence = ++nextSequence
            pendingSequence = sequence
            signaling.sendRelayRequest(sessionId, sequence, RelayAction.Renew, initial.grantId)
        }
    }

    suspend fun release(signaling: SignalingService) {
        if (!released.compareAndSet(false, true)) return
        stopped.value = true
        closePeer() // Media stops before any potentially slow signaling cleanup.
        if (!installed.value) return // Never release a malformed or foreign initial grant.
        withContext(NonCancellable) {
            withTimeoutOrNull(500) {
                runCatchingNonCancel {
                    signaling.sendRelayRequest(sessionId, nextSequence + 1, RelayAction.Release, initial.grantId)
                }
            }
        }
    }
}

internal fun hasTurn(servers: List<IceServerConfig>): Boolean = servers.any { server ->
    server.urls.any { it.startsWith("turn:", ignoreCase = true) || it.startsWith("turns:", ignoreCase = true) }
}

internal fun stunOnly(servers: List<IceServerConfig>): List<IceServerConfig> = servers.mapNotNull { server ->
    server.urls.filter { it.startsWith("stun:", ignoreCase = true) || it.startsWith("stuns:", ignoreCase = true) }
        .takeIf { it.isNotEmpty() }?.let { IceServerConfig(it, "", "") }
}
