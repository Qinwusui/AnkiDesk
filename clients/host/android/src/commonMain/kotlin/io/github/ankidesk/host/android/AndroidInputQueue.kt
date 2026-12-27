package io.github.ankidesk.host.android

import io.github.ankidesk.domain.session.RemoteInputCommand
import io.github.ankidesk.domain.session.RemoteMouseButton
import io.github.ankidesk.domain.session.RemoteTouchKind
import kotlin.math.abs

private const val MAX_PENDING_INPUT = 64
private const val MAX_GESTURE_MS = 5_000

/** Main-thread gesture serialization: Android cancels a gesture if another starts early. */
internal class AndroidInputQueue
    @JvmOverloads
    constructor(
        private val nowMs: () -> Long,
        private val readGeometry: () -> AndroidDisplayGeometry? = { null },
        private val dispatch: (RemoteInputCommand, () -> Unit) -> Unit,
    ) {
        private val pending = ArrayDeque<RemoteInputCommand>()
        private var held: RemoteInputCommand.MouseButton? = null
        private var pressedAt = 0L
        private var ticket = 0L
        private var active: Long? = null
        private var activeDone: (() -> Unit)? = null
        private val releaseWaiters = mutableListOf<(Boolean) -> Unit>()
        var geometry: AndroidDisplayGeometry? = null
            private set
        var quarantined: Boolean = false
            private set

        fun submit(command: RemoteInputCommand) = submit(command, readGeometry())

        fun submit(command: RemoteInputCommand, expectedGeometry: AndroidDisplayGeometry?) {
            geometryChanged()
            if (quarantined || expectedGeometry != geometry) return
            when (command) {
                is RemoteInputCommand.MovePointer -> {
                    Unit
                }

                is RemoteInputCommand.MouseButton -> {
                    submitMouseButton(command)
                }

                is RemoteInputCommand.TouchGesture -> {
                    enqueue(command.copy(durationMs = command.durationMs.coerceIn(20, MAX_GESTURE_MS)))
                }

                else -> {
                    enqueue(command)
                }
            }
        }

        private fun submitMouseButton(command: RemoteInputCommand.MouseButton) {
            if (command.down) {
                held = command
                pressedAt = nowMs()
                return
            }
            val down = held?.takeIf { it.button == command.button } ?: return
            held = null
            if (command.button == RemoteMouseButton.Right) {
                enqueue(
                    RemoteInputCommand.TouchGesture(
                        RemoteTouchKind.LongPress,
                        down.normX,
                        down.normY,
                        down.normX,
                        down.normY,
                        650,
                    ),
                )
            } else if (command.button == RemoteMouseButton.Left) {
                val duration = (nowMs() - pressedAt).coerceIn(20, MAX_GESTURE_MS.toLong()).toInt()
                val moved = abs(command.normX - down.normX) + abs(command.normY - down.normY) > .005f
                val kind =
                    when {
                        moved -> RemoteTouchKind.Swipe
                        duration >= 500 -> RemoteTouchKind.LongPress
                        else -> RemoteTouchKind.Tap
                    }
                enqueue(RemoteInputCommand.TouchGesture(kind, down.normX, down.normY, command.normX, command.normY, duration))
            }
        }

        /** A release invalidates queued ownership, but an accepted native stroke still owns its completion. */
        fun release() = release { }

        fun release(onReleased: (Boolean) -> Unit) {
            held = null
            pending.clear()
            if (quarantined) {
                onReleased(false)
            } else if (active == null) {
                onReleased(true)
            } else {
                releaseWaiters += onReleased
            }
        }

        fun geometryChanged() {
            val current = readGeometry()
            if (current == geometry) return
            geometry = current
            release()
        }

        /** The finite native callback did not arrive. Fail closed across service rebindings. */
        fun nativeCompletionMissing(completion: () -> Unit): Boolean {
            if (activeDone !== completion) return false
            quarantined = true
            held = null
            pending.clear()
            completeRelease(false)
            return true
        }

        private fun completeRelease(completed: Boolean) {
            val waiters = releaseWaiters.toList()
            releaseWaiters.clear()
            waiters.forEach { it(completed) }
        }

        private fun enqueue(command: RemoteInputCommand) {
            if (pending.size >= MAX_PENDING_INPUT) return
            pending.addLast(command)
            drain()
        }

        private fun drain() {
            geometryChanged()
            if (quarantined || active != null || pending.isEmpty()) return
            val command = pending.removeFirst()
            val current = ++ticket
            active = current
            val done: () -> Unit = {
                if (active == current) {
                    active = null
                    activeDone = null
                    quarantined = false
                    completeRelease(true)
                    drain()
                }
            }
            activeDone = done
            try {
                dispatch(command, done)
            } catch (_: RuntimeException) {
                nativeCompletionMissing(done)
            }
        }
    }

/** Process lifetime, independent of AccessibilityService object replacement. Accessed on main. */
internal class AndroidInputOwner(nowMs: () -> Long, readGeometry: () -> AndroidDisplayGeometry?) {
    private var binding: Any? = null
    private var dispatch: ((RemoteInputCommand, () -> Unit) -> Unit)? = null
    val queue =
        AndroidInputQueue(nowMs, readGeometry) { command, done ->
            val current = dispatch
            if (current == null) done() else current(command, done)
        }

    fun bind(owner: Any, dispatcher: (RemoteInputCommand, () -> Unit) -> Unit) {
        queue.release()
        binding = owner
        dispatch = dispatcher
    }

    fun unbind(owner: Any) {
        if (binding !== owner) return
        queue.release()
        binding = null
        dispatch = null
    }

    fun submit(owner: Any, command: RemoteInputCommand, geometry: AndroidDisplayGeometry?) {
        if (binding === owner) queue.submit(command, geometry)
    }
}

internal fun insertAtSelection(value: String, start: Int, end: Int, inserted: String): String {
    if (start < 0 || end < 0) return value + inserted
    val from = minOf(start, end).coerceIn(0, value.length)
    val to = maxOf(start, end).coerceIn(from, value.length)
    return value.replaceRange(from, to, inserted)
}

/** Accessed only on the capture worker; callbacks retain the generation they belong to. */
internal class ProjectionGrant<T> {
    var generation: Long = 0
        private set
    var grant: T? = null
        private set

    fun replace(value: T): Long {
        generation++
        grant = value
        return generation
    }

    fun prepare(value: T, start: () -> Boolean): Boolean {
        val owner = replace(value)
        var prepared = false
        try {
            prepared = start()
            return prepared
        } finally {
            if (!prepared) revoke(owner)
        }
    }

    fun revoke(expected: Long): Boolean {
        if (expected != generation || grant == null) return false
        grant = null
        return true
    }
}
