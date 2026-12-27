package io.github.ankidesk.ui.app

import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.currentCoroutineContext
import kotlinx.coroutines.delay
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.isActive
import kotlinx.coroutines.launch
import kotlinx.coroutines.withTimeoutOrNull
import io.github.ankidesk.domain.auth.SessionState
import io.github.ankidesk.domain.device.normalizeConnectCode
import io.github.ankidesk.domain.session.SignalingEvent
import io.github.ankidesk.session.FileAuthenticationFailure
import io.github.ankidesk.session.FileTransport
import io.github.ankidesk.session.FileWire
import io.github.ankidesk.session.TransferInterrupted
import kotlinx.coroutines.IO
import kotlinx.coroutines.flow.updateAndGet
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import okio.ByteString.Companion.encodeUtf8
import okio.IOException
import kotlin.concurrent.Volatile
import kotlin.random.Random
import kotlin.time.Clock
import kotlin.time.TimeSource
import kotlin.uuid.Uuid

internal const val DAY_MS = 86_400_000L
private const val KEEP_MS = DAY_MS * 7
private const val MAX_TASKS = 256

private fun now() = Clock.System.now().toEpochMilliseconds()

private val origin = TimeSource.Monotonic.markNow()
internal fun transferNanos() = origin.elapsedNow().inWholeNanoseconds

private fun day() = now() / DAY_MS

private fun randomId() = Uuid.random().toString()

internal fun transferNamespace(owner: SessionState.SignedIn): String =
    connectionPasswordScope(owner.serverUrl, owner.user.id, requireNotNull(owner.currentDeviceId)).encodeUtf8().sha256().hex()

internal fun InboxTrust.charge(bytes: Long, today: Long): InboxTrust? {
    val consumed = if (today == day) used else 0L
    if (bytes < 0 || bytes > quota - consumed) return null
    return copy(day = today, used = consumed + bytes)
}

internal fun TransferBoard.reopened(): TransferBoard =
    copy(
        tasks =
            tasks.map { task ->
                if (task.finished) task else task.copy(phase = TransferPhase.Paused, speed = 0, route = null, error = "restart")
            },
    )

internal fun effectiveLimit(global: Long, task: Long, rtt: Long?): Long {
    val interactive =
        when {
            rtt == null -> 0L
            rtt >= 300 -> 128L * 1024
            rtt >= 150 -> 512L * 1024
            rtt >= 80 -> 2 * MIB
            else -> 8 * MIB
        }
    return listOf(global, task, interactive).filter { it > 0 }.minOrNull() ?: 0L
}

/** One lease across both directions. Session disconnect never cancels the file queue. */
internal class StreamTransfers(
    private val transport: FileTransport,
    private val store: TransferStorage,
    directory: TransferFile,
    parent: CoroutineScope,
    private val remoteLatency: () -> Long?,
    private val defaultAutoReceiveDestination: (() -> String?)? = null,
) : TransferCenter {
    private val scope = CoroutineScope(parent.coroutineContext + SupervisorJob(parent.coroutineContext[Job]) + Dispatchers.IO)
    private val journal = TransferJournal(directory)
    private val state = MutableStateFlow(journal.load().reopened())
    override val board: StateFlow<TransferBoard> = state.asStateFlow()

    private class Lease(
        val job: Job,
        @Volatile var id: String?,
    )

    private val active = MutableStateFlow<Lease?>(null)
    private val useMobile = MutableStateFlow(emptySet<String>())
    private val retry = MutableStateFlow(emptyMap<String, Long>())
    private val failures = MutableStateFlow(emptyMap<String, Int>())
    private val writeLock = Mutex()

    private fun task(id: String) = state.value.tasks.firstOrNull { it.id == id }

    private val stopped = setOf(TransferPhase.Paused, TransferPhase.Cancelled, TransferPhase.Mobile)

    private fun change(id: String, block: (FileTask) -> FileTask) {
        state.update { old -> old.copy(tasks = old.tasks.map { if (it.id == id) block(it) else it }) }
    }

    private suspend fun save() {
        writeLock.withLock { if (scope.isActive) journal.persist(state.value) }
    }

    private fun persistLater() {
        scope.launch { runCatching { save() } }
    }

    init {
        scope.launch {
            transport.invites.collect { offer ->
                if (offer.transferRoute != 0 && transport.connected) {
                    if (!claim(null) { incoming(offer, it) }) runCatching { transport.busy(offer) }
                }
            }
        }
        scope.launch {
            var nextCleanup = 0L
            while (isActive) {
                if (active.value == null && now() >= nextCleanup) {
                    state.value.tasks.filter { now() - it.updated > KEEP_MS && it.phase != TransferPhase.Queued }.forEach { expired ->
                        if (active.value?.id != expired.id) runCatching { remove(expired) }
                    }
                    nextCleanup = now() + 60_000L
                }
                if (transport.connected && active.value == null) {
                    state.value.tasks
                        .firstOrNull {
                            it.outgoing && (it.phase == TransferPhase.Queued || it.phase == TransferPhase.Interrupted) &&
                                (retry.value[it.id] ?: 0) <= now()
                        }?.let { pending ->
                            claim(pending.id) { outgoing(pending.id) }
                        }
                }
                delay(350)
            }
        }
        scope.launch {
            while (isActive) {
                val t = active.value?.id?.let(::task)
                if (t != null && !t.finished && t.phase !in stopped && isMobileBlocked(t.id)) {
                    halt(t.id, TransferPhase.Mobile, "mobile")
                }
                if (t == null && state.value.tasks.any { it.phase == TransferPhase.Mobile } && !store.mobile()) {
                    state.value.tasks
                        .filter { it.phase == TransferPhase.Mobile }
                        .forEach { act(it.id, TransferAction.Continue) }
                }
                runCatching { store.background(t) }
                delay(1200)
            }
        }
    }

    private fun claim(id: String?, work: suspend (Lease) -> Unit): Boolean {
        lateinit var lease: Lease
        val job =
            scope.launch(start = CoroutineStart.LAZY) {
                try {
                    work(lease)
                } catch (e: CancellationException) {
                    if (currentCoroutineContext().isActive) lease.id?.let { interrupted(it, "network") }
                    throw e
                } catch (e: Exception) {
                    lease.id?.let { handleFailure(it, e) }
                } finally {
                    runCatching { save() }
                    active.compareAndSet(lease, null)
                }
            }
        lease = Lease(job, id)
        if (!active.compareAndSet(null, lease)) {
            job.cancel()
            return false
        }
        job.invokeOnCompletion { active.compareAndSet(lease, null) }
        job.start()
        return true
    }

    private fun handleFailure(id: String, e: Exception) {
        val t = task(id) ?: return
        if (t.finished || t.phase in stopped) return
        when (e) {
            is LocalPause -> {
                status(id, if (e.reason == "mobile") TransferPhase.Mobile else TransferPhase.Paused, e.reason)
            }

            is PeerStop -> {
                when (e.reason) {
                    "cancel" -> {
                        status(id, TransferPhase.Cancelled, "declined")
                        clean(t)
                    }

                    else -> {
                        interrupted(id, "peer")
                    }
                }
            }

            is TransferInterrupted -> {
                interrupted(id, "network")
            }

            is FileAuthenticationFailure -> {
                status(id, TransferPhase.Failed, "access")
            }

            is IOException -> {
                status(id, TransferPhase.Failed, "io")
            }

            else -> {
                status(id, TransferPhase.Failed, if (isAccessDenied(e)) "access" else "invalid")
            }
        }
    }

    private fun interrupted(id: String, message: String) {
        val consecutive = failures.updateAndGet { it + (id to minOf(5, (it[id] ?: 0) + 1)) }.getValue(id)
        val next = now() + (3000L shl (consecutive - 1)) + Random.nextLong(500, 2000)
        retry.update { it + (id to next) }
        status(id, TransferPhase.Interrupted, message)
    }

    private fun status(id: String, phase: TransferPhase, error: String = "") {
        change(id) { it.copy(phase = phase, speed = 0, error = error) }
    }

    private fun isMobileBlocked(id: String) = !state.value.alwaysMobile && id !in useMobile.value && store.mobile()

    override fun discardDraft(refs: List<String>) {
        if (refs.isNotEmpty()) scope.launch { store.releaseSources(refs) }
    }

    override fun queue(peer: String, sources: List<String>, paste: Boolean) {
        if (peer.isBlank() || sources.isEmpty() || sources.size > MAX_ENTRIES) return
        val task =
            FileTask(
                randomId(),
                peer,
                sources
                    .first()
                    .substringAfterLast('/')
                    .substringAfterLast('\\')
                    .takeLast(120),
                true,
                sources = sources,
                paste = paste,
                updated = now(),
            )
        state.update { it.copy(tasks = it.tasks + task) }
        persistLater()
    }

    override fun queueByCode(connectCode: String, sources: List<String>) {
        val normalized = normalizeConnectCode(connectCode) ?: return
        if (sources.isEmpty() || sources.size > MAX_ENTRIES) return
        val task =
            FileTask(
                id = randomId(),
                peer = "code:$normalized",
                name =
                    sources
                        .first()
                        .substringAfterLast('/')
                        .substringAfterLast('\\')
                        .takeLast(120),
                outgoing = true,
                sources = sources,
                paste = false,
                updated = now(),
                connectCode = normalized,
            )
        state.update { it.copy(tasks = it.tasks + task) }
        persistLater()
    }

    private suspend fun outgoing(id: String) {
        val initial = task(id) ?: return
        if (initial.phase != TransferPhase.Queued && initial.phase != TransferPhase.Interrupted) return
        if (isMobileBlocked(id)) {
            status(id, TransferPhase.Mobile, "mobile")
            return
        }
        status(id, TransferPhase.Indexing)
        val plan = indexSources(store, initial.sources)
        currentCoroutineContext().ensureActive()
        if (initial.manifest.isNotEmpty() && initial.manifest != plan.hash) throw LocalPause("changed")
        change(id) {
            it.copy(
                phase = TransferPhase.Connecting,
                name =
                    plan.entries
                        .first()
                        .item.name,
                total = plan.total,
                entries = plan.entries.size,
                manifest = plan.hash,
                error = "",
            )
        }
        save()
        val runSend: suspend (FileWire) -> Unit = { wire ->
            guarded(id, wire) {
                status(id, TransferPhase.Waiting)
                stream(id, wire).send(requireNotNull(task(id)), plan) { label ->
                    change(id) { it.copy(phase = TransferPhase.ConfirmTarget, approved = false, targetLabel = label) }
                    awaitApproval(id)
                }
                complete(id)
                store.releaseSources(initial.sources)
            }
        }
        val onRoute: (io.github.ankidesk.session.TransferRoute) -> Unit = { route ->
            change(id) { it.copy(route = route) }
        }
        if (initial.connectCode.isNotBlank()) {
            transport.sendByCode(initial.connectCode, onRoute, runSend)
        } else {
            transport.send(initial.peer, onRoute, runSend)
        }
    }

    private suspend fun incoming(invite: SignalingEvent.IncomingConnect, lease: Lease) {
        transport.receive(invite) { wire ->
            val offer = wire.readOffer()
            val previous = task(offer.id)
            if (previous != null) {
                require(
                    !previous.outgoing && previous.peer == invite.controllerDeviceId && previous.manifest == offer.hash &&
                        previous.total == offer.size && previous.entries == offer.entries && previous.name == offer.summary &&
                        previous.paste == offer.paste,
                )
                if (previous.phase == TransferPhase.Cancelled) {
                    wire.stopTransfer("cancel")
                    return@receive
                }
                if (previous.phase == TransferPhase.Complete) {
                    wire.completedOffer()
                    return@receive
                }
                if (previous.phase in listOf(TransferPhase.Paused, TransferPhase.Failed, TransferPhase.Mobile)) {
                    wire.stopTransfer("pause")
                    return@receive
                }
            } else if (state.value.tasks.count { !it.finished } >= MAX_TASKS) {
                wire.stopTransfer("busy")
                return@receive
            }
            lease.id = offer.id
            val record =
                previous ?: FileTask(
                    offer.id,
                    invite.controllerDeviceId,
                    offer.summary,
                    false,
                    paste = offer.paste,
                    manifest = offer.hash,
                    entries = offer.entries,
                    total = offer.size,
                    localKey = randomId(),
                    updated = now(),
                )
            registerOffer(
                record.copy(
                    route =
                        io.github.ankidesk.session.TransferRoute.entries
                            .single { it.code == invite.transferRoute },
                    error = "",
                ),
            )
            guarded(record.id, wire) {
                if (isMobileBlocked(record.id)) {
                    status(record.id, TransferPhase.Mobile, "mobile")
                    wire.stopTransfer("pause")
                    return@guarded
                }
                val approved = awaitApproval(record.id)
                save()
                Receipt(journal.receipt(approved)).use { receipt ->
                    stream(record.id, wire).receive(approved, receipt, onVerified = {
                        complete(record.id)
                    }) { path -> change(record.id) { it.copy(lastSaved = path) } }
                }
            }
        }
    }

    private fun registerOffer(record: FileTask) {
        state.update { current ->
            val defaultDestination =
                if (!record.approved) defaultAutoReceiveDestination?.invoke()?.takeIf(String::isNotBlank) else null
            val trust = current.trusted[record.peer]
            val charged = if (!record.approved && defaultDestination == null) trust?.charge(record.total, day()) else null
            val auto = defaultDestination != null || charged != null
            val destination =
                when {
                    defaultDestination != null -> defaultDestination
                    charged != null -> requireNotNull(trust).folder
                    else -> record.destination
                }
            val task =
                record.copy(
                    approved = record.approved || auto,
                    trusted = record.trusted || charged != null,
                    destination = destination,
                    phase = if (record.approved || auto) TransferPhase.Waiting else TransferPhase.ReceivingOffer,
                )
            current.copy(
                tasks = current.tasks.filterNot { it.id == task.id } + task,
                trusted = if (charged == null) current.trusted else current.trusted + (record.peer to charged),
            )
        }
    }

    private suspend fun awaitApproval(id: String): FileTask {
        val board =
            withTimeoutOrNull(MAX_WAIT) {
                state.first { b ->
                    b.tasks.any { it.id == id && it.approved }
                }
            } ?: throw LocalPause("timeout")
        return board.tasks.single { it.id == id }
    }

    private suspend fun guarded(id: String, wire: FileWire, block: suspend () -> Unit) {
        try {
            block()
        } catch (e: CancellationException) {
            val t = task(id)
            when (t?.phase) {
                TransferPhase.Complete -> Unit
                TransferPhase.Cancelled -> wire.stopTransfer("cancel")
                else -> wire.stopTransfer("pause")
            }
            throw e
        } catch (e: LocalPause) {
            // Publish our decision BEFORE notifying the peer. Its immediate close can win
            // structured cancellation and otherwise turn e.g. disk-full into an endless retry.
            status(id, if (e.reason == "mobile") TransferPhase.Mobile else TransferPhase.Paused, e.reason)
            save()
            wire.stopTransfer("pause")
            throw e
        } catch (e: PeerStop) {
            if (e.reason == "cancel") {
                status(id, TransferPhase.Cancelled, "declined")
                task(id)?.let(::clean)
                save()
            }
            throw e
        }
    }

    private fun stream(id: String, wire: FileWire): FileStream {
        var tick = transferNanos()
        var done = -1L
        var published = 0L
        var ceiling = 0L
        var deadline = 0L
        var lastCheckpoint = transferNanos()
        return FileStream(wire, store, {
            val ts = transferNanos()
            if (ts >= deadline) {
                if (isMobileBlocked(id)) throw LocalPause("mobile")
                val b = state.value
                val t = b.tasks.single { it.id == id }
                ceiling = effectiveLimit(if (t.outgoing) b.upload else b.download, t.limit, remoteLatency())
                deadline = ts + 200_000_000L
            }
            ceiling
        }) { index, name, bytes, checking ->
            val time = transferNanos()
            if (done < 0L) {
                done = bytes
                tick = time
            }
            if (time - published >= 200_000_000L) {
                val elapsed = time - tick
                change(id) { t ->
                    val speed =
                        if (elapsed >= 750_000_000L) {
                            (
                                (bytes - done).coerceAtLeast(
                                    0,
                                ) * 1_000_000_000.0 / elapsed
                            ).toLong()
                        } else {
                            t.speed
                        }
                    if (t.phase in
                        stopped
                    ) {
                        t
                    } else {
                        t.copy(
                            phase = if (checking) TransferPhase.Checking else TransferPhase.Transferring,
                            current = name,
                            index =
                                index + 1,
                            bytes = bytes,
                            speed = speed,
                            updated = now(),
                            error = "",
                        )
                    }
                }
                if (elapsed >= 750_000_000L) {
                    done = bytes
                    tick = time
                }
                failures.update { it - id }
                if (time - lastCheckpoint > 10_000_000_000L) {
                    persistLater()
                    lastCheckpoint = time
                }
                published = time
            }
        }
    }

    private suspend fun complete(id: String) {
        change(id) { it.copy(phase = TransferPhase.Complete, index = it.entries, bytes = it.total, speed = 0, updated = now(), error = "") }
        useMobile.update { it - id }
        retry.update { it - id }
        failures.update { it - id }
        save()
        // A completed receipt is removed by clean() with its task, after the file handle has closed.
    }

    override fun accept(id: String, folder: String, trust: Boolean, quota: Long) {
        if (folder.isBlank() || quota < 0) return
        state.update { b ->
            val offer =
                b.tasks.firstOrNull {
                    it.id == id && !it.outgoing && !it.approved && it.phase == TransferPhase.ReceivingOffer
                } ?: return@update b
            val previous = b.trusted[offer.peer]?.takeIf { it.day == day() }
            val grant = InboxTrust(folder, day(), previous?.used ?: 0, quota)
            b.copy(
                lastFolder = folder,
                trusted = if (trust) b.trusted + (offer.peer to grant) else b.trusted,
                tasks =
                    b.tasks.map {
                        if (it.id == id) {
                            it.copy(
                                approved = true,
                                destination = folder,
                                phase = TransferPhase.Waiting,
                            )
                        } else {
                            it
                        }
                    },
            )
        }
        persistLater()
    }

    override fun relink(id: String, sources: List<String>) {
        val t = task(id) ?: return
        if (!t.outgoing || t.phase !in setOf(TransferPhase.Paused, TransferPhase.Failed) || sources.isEmpty()) return
        // Keep the advertised manifest and peer identity: a new URI cannot silently substitute different content.
        change(id) { it.copy(sources = sources.distinct(), phase = TransferPhase.Queued, updated = now(), error = "") }
        discardDraft(t.sources - sources.toSet())
        retry.update { it - id }
        persistLater()
    }

    override fun revoke(peer: String) {
        state.update { b -> b.copy(trusted = b.trusted - peer) }
        state.value.tasks
            .filter { it.peer == peer && it.trusted && !it.finished }
            .forEach { act(it.id, TransferAction.Cancel) }
        persistLater()
    }

    private fun halt(id: String, phase: TransferPhase, reason: String) {
        val owner = active.value?.takeIf { it.id == id }
        status(id, phase, reason)
        owner?.job?.cancel()
        scope.launch {
            owner?.job?.join()
            if (phase == TransferPhase.Cancelled) task(id)?.let(::clean)
            save()
        }
    }

    override fun act(id: String, action: TransferAction) {
        val task = task(id) ?: return
        when (action) {
            TransferAction.Confirm -> {
                if (task.outgoing &&
                    task.phase == TransferPhase.ConfirmTarget
                ) {
                    change(id) { it.copy(approved = true, phase = TransferPhase.Waiting) }
                }
            }

            TransferAction.Pause -> {
                if (!task.finished) halt(id, TransferPhase.Paused, "")
            }

            TransferAction.Cancel -> {
                if (!task.finished) halt(id, TransferPhase.Cancelled, "")
            }

            TransferAction.Remove -> {
                if (task.finished || task.phase == TransferPhase.Paused ||
                    task.phase == TransferPhase.Failed
                ) {
                    scope.launch { remove(task) }
                }
            }

            TransferAction.Extend -> {
                change(id) { it.copy(updated = now()) }
            }

            TransferAction.Continue, TransferAction.MobileOnce -> {
                if (task.finished ||
                    task.phase !in setOf(TransferPhase.Mobile, TransferPhase.Paused, TransferPhase.Failed, TransferPhase.Interrupted)
                ) {
                    return
                }
                if (action == TransferAction.MobileOnce) useMobile.update { it + id }
                retry.update { it - id }
                status(id, if (task.outgoing) TransferPhase.Queued else TransferPhase.Interrupted)
            }
        }
        persistLater()
    }

    private fun clean(t: FileTask) {
        if (t.outgoing) {
            store.releaseSources(t.sources)
        } else {
            val f = journal.receipt(t)
            if (t.phase != TransferPhase.Complete && f.present() && t.destination.isNotEmpty()) {
                runCatching {
                    Receipt(f).use { store.stage(t.destination, t.localKey + "-" + it.count).discard() }
                }
            }
            f.discard()
        }
        retry.update { it - t.id }
        useMobile.update { it - t.id }
        failures.update { it - t.id }
    }

    private suspend fun remove(t: FileTask) {
        if (active.value?.id == t.id) return
        clean(t)
        state.update { b -> b.copy(tasks = b.tasks.filterNot { it.id == t.id }) }
        save()
    }

    override fun limit(id: String?, bytesPerSecond: Long, upload: Boolean) {
        require(bytesPerSecond >= 0)
        if (id == null) {
            state.update { if (upload) it.copy(upload = bytesPerSecond) else it.copy(download = bytesPerSecond) }
        } else {
            change(id) { it.copy(limit = bytesPerSecond) }
        }
        persistLater()
    }

    override fun allowMobile(value: Boolean) {
        state.update { it.copy(alwaysMobile = value) }
        if (value) {
            state.value.tasks
                .filter { it.phase == TransferPhase.Mobile }
                .forEach { act(it.id, TransferAction.Continue) }
        }
        persistLater()
    }

    override fun close() {
        scope.cancel()
        runCatching { store.background(null) }
    }
}
