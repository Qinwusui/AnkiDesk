package io.github.ankidesk.ui.app

import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.launch
import kotlinx.coroutines.sync.Mutex
import kotlinx.coroutines.sync.withLock
import io.github.ankidesk.domain.auth.SessionState
import io.github.ankidesk.domain.session.HostAgentController
import io.github.ankidesk.domain.session.MIN_HOST_PASSWORD_LENGTH
import io.github.ankidesk.feature.devices.HostAccessSaveState

/** The host secret is separate from login credentials and remembered passwords for other devices. */
internal class HostAccessPreferences(private val vault: () -> ConnectionPasswordVault?, scope: CoroutineScope) {
    private val authorization = MutableStateFlow<HostAccessSession?>(null)
    private val mutex = Mutex()
    private val unavailable = MutableStateFlow(false)
    val restoreRequired = unavailable.asStateFlow()
    private val saving = MutableStateFlow(HostAccessSaveState.Idle)
    val saveState = saving.asStateFlow()
    private val writes = Channel<suspend () -> Unit>(Channel.UNLIMITED)

    init {
        scope.launch {
            for (write in writes) write()
        }
    }

    fun observe(state: SessionState) {
        if (state is SessionState.Loading) return
        val identity = (state as? SessionState.SignedIn)?.hostAccessIdentity()
        if (authorization.value?.identity == identity) return
        authorization.value = identity?.let(::HostAccessSession)
        unavailable.value = false
        saving.value = HostAccessSaveState.Idle
    }

    suspend fun restore(state: SessionState.SignedIn, requested: Boolean = false, apply: suspend (String, Boolean) -> Unit) {
        val session = authorization.value ?: return
        if (session.identity == state.hostAccessIdentity()) update(session, requested, apply)
    }

    fun wrap(host: HostAgentController, applyPolicy: suspend (String, Boolean) -> Unit): HostAgentController =
        object : HostAgentController by host {
            override fun setAccessPassword(password: String) = change { it.withPermanent(password) }

            override fun setRequireAccessPassword(required: Boolean) = change { it.withRequired(required) }

            private fun change(edit: (HostAccessRecord) -> HostAccessRecord) {
                val session = authorization.value ?: return
                writes.trySend { update(session, requested = false, apply = applyPolicy, edit = edit) }
            }
        }

    private suspend fun update(
        session: HostAccessSession,
        requested: Boolean,
        apply: suspend (String, Boolean) -> Unit,
        edit: ((HostAccessRecord) -> HostAccessRecord)? = null,
    ) = mutex.withLock {
        if (authorization.value !== session) return@withLock
        if (edit != null) saving.value = HostAccessSaveState.Saving
        val result =
            runCatching {
                val next = readOrEdit(session, requested, edit)
                // A startup read may have failed. Apply both fields together even for a switch-only edit.
                if (next != null && authorization.value === session) apply(next.permanent, next.required)
            }
        result.exceptionOrNull()?.let { if (it is CancellationException) throw it }
        if (authorization.value === session) {
            unavailable.value = result.isFailure
            saving.value = if (result.isSuccess) HostAccessSaveState.Idle else HostAccessSaveState.Failed
        }
    }

    private fun readOrEdit(
        session: HostAccessSession,
        requested: Boolean,
        edit: ((HostAccessRecord) -> HostAccessRecord)?,
    ): HostAccessRecord? {
        val store = vault()
        val key = session.identity.storageKey
        val previous = if (store == null) session.inMemory else store.readHostRecord(key, requested)
        if (edit == null || authorization.value !== session) return previous
        val next = edit(previous ?: HostAccessRecord())
        if (store == null) session.inMemory = next else store.write(key, next.encode())
        return next
    }
}

private class HostAccessSession(val identity: HostAccessIdentity) {
    // Only for profiles that intentionally have no persistence. A vault exception never falls back here.
    var inMemory: HostAccessRecord? = null
}

private fun ConnectionPasswordVault.readHostRecord(key: String, requested: Boolean): HostAccessRecord? {
    val encoded = (if (requested) readWithConsent(key) else read(key)) ?: return null
    return checkNotNull(decodeHostAccessRecord(encoded)) { "Invalid host access record" }
}

internal class HostAccessRecord(val permanent: String = "", val required: Boolean = false) {
    fun withPermanent(value: String): HostAccessRecord {
        require(value.isEmpty() || value.length >= MIN_HOST_PASSWORD_LENGTH)
        return HostAccessRecord(value, required)
    }

    fun withRequired(value: Boolean) = HostAccessRecord(permanent, value)

    fun encode(): String = (if (required) "required" else "optional") + "\n" + permanent
}

internal fun decodeHostAccessRecord(encoded: String): HostAccessRecord? {
    val delimiter = encoded.indexOf('\n')
    if (delimiter < 0) return null
    val permanent = encoded.substring(delimiter + 1)
    return when (encoded.substring(0, delimiter)) {
        "required" -> HostAccessRecord(permanent, true)
        "optional" -> HostAccessRecord(permanent, false)
        else -> null
    }?.takeIf { permanent.isEmpty() || permanent.length >= MIN_HOST_PASSWORD_LENGTH }
}

private data class HostAccessIdentity(val storageKey: String, val epoch: Long)

private fun SessionState.SignedIn.hostAccessIdentity() =
    HostAccessIdentity("host-access-v1:" + connectionPasswordScope(serverUrl, user.id, ""), authenticationEpoch)
