package io.github.ankidesk.ui.app

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.withTimeout
import io.github.ankidesk.session.FileTransport
import java.io.File

// Test-only private storage. Drive the actual Android queue, journal, rate
// limiter and on-wire resume protocol, not a second handcrafted file sender.
internal suspend fun runResumeFixture(
    files: FileTransport,
    peer: String,
    root: File,
    storage: TransferStorage,
    revoke: Boolean,
    status: (String) -> Unit,
) {
    val source = root.resolve("checkpoint.bin")
    val size = 8 * MIB + 7L
    check(root.name == "native-lab" && source.canonicalFile.parentFile == root.canonicalFile)
    check(source.isFile && source.length() == size)
    val dir = root.resolve("resume-journal")
    check(dir.mkdir())
    val journal = TransferJournal(dir)
    val rate = 512 * 1024L
    val paths = listOf(source.canonicalPath)
    suspend fun awaitMarker(name: String) = withTimeout(50_000) {
        val marker = root.resolve(name)
        while (!marker.isFile) delay(100)
        check(marker.delete())
    }
    suspend fun withQueue(run: suspend (StreamTransfers) -> FileTask): FileTask {
        val parent = SupervisorJob()
        val queue = StreamTransfers(files, storage, dir, CoroutineScope(parent + Dispatchers.IO), remoteLatency = { null })
        try {
            return run(queue)
        } finally {
            queue.close()
            parent.cancelAndJoin()
        }
    }
    suspend fun StreamTransfers.waitFor(condition: (FileTask) -> Boolean): FileTask =
        withTimeout(55_000) {
            board.first { board ->
                val t = board.tasks.singleOrNull() ?: return@first false
                check(t.peer == peer && t.outgoing && t.sources == paths)
                check(condition(t) || (!t.finished && t.phase != TransferPhase.Failed))
                condition(t)
            }.tasks.single()
        }
    val saved = withQueue { queue ->
        queue.limit(null, rate, true)
        queue.queue(peer, paths, false)
        val running = queue.waitFor { it.phase == TransferPhase.Transferring && it.bytes >= MIB }
        check(running.total == size && running.bytes < size && running.manifest.length == 64)
        queue.act(running.id, TransferAction.Pause)
        withTimeout(8_000) {
            while (journal.load().tasks.singleOrNull()?.phase != TransferPhase.Paused) delay(50)
        }
        queue.board.value.tasks.single().also { check(it.phase == TransferPhase.Paused) }
    }
    withQueue { queue ->
        val paused = queue.board.value.tasks.single()
        check(paused == saved.copy(phase = TransferPhase.Paused, speed = 0, route = null, error = "restart"))
        check(queue.board.value.upload == rate && paused.id == saved.id)
        status("queue-reopened")
        awaitMarker("resume")
        queue.act(saved.id, TransferAction.Continue)
        val resumed = queue.waitFor { it.phase == TransferPhase.Transferring && it.bytes > saved.bytes }
        check(resumed.id == saved.id && resumed.manifest == saved.manifest)
        status("resume-progress")
        if (revoke) {
            val stopped = queue.waitFor { it.phase == TransferPhase.Interrupted }
            check(stopped.id == saved.id && stopped.bytes < size)
            // The controller explicitly resumes only after the receiver has
            // verified that no more bytes were written after cancellation.
            queue.act(saved.id, TransferAction.Pause)
            check(queue.board.value.tasks.single().phase == TransferPhase.Paused)
            status("resume-stopped")
            awaitMarker("manual")
            queue.act(saved.id, TransferAction.Continue)
        }
        queue.waitFor { it.phase == TransferPhase.Complete }.also {
            check(it.id == saved.id && it.manifest == saved.manifest && it.bytes == size && it.total == size)
        }
    }
}
