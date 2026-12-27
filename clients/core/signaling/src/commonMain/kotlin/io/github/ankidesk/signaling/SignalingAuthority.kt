package io.github.ankidesk.signaling

import kotlinx.coroutines.ExperimentalForInheritanceCoroutinesApi
import kotlinx.coroutines.InternalCoroutinesApi
import kotlinx.coroutines.flow.FlowCollector
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.update
import io.github.ankidesk.domain.session.SignalingKickReason

internal data class ConnectionOwner(val connection: Long, val account: Long, val authentication: Long)

private data class OwnedKick(val owner: ConnectionOwner, val reason: SignalingKickReason)

private data class AuthorityState(val connection: Long = 0, val account: Long = 0, val kick: OwnedKick? = null)

/** Keeps socket cancellation separate from the account identity which owns a terminal kick. */
internal class SignalingAuthority(private val authenticationEpoch: () -> Long) {
    private val state = MutableStateFlow(AuthorityState())
    val terminalKick: StateFlow<SignalingKickReason?> = TerminalState()

    fun capture(): ConnectionOwner = state.value.let { ConnectionOwner(it.connection, it.account, authenticationEpoch()) }

    fun isCurrent(owner: ConnectionOwner): Boolean =
        state.value.let {
            it.connection == owner.connection && it.account == owner.account && authenticationEpoch() == owner.authentication
        }

    fun stop() {
        state.update { it.copy(connection = it.connection + 1) }
    }

    fun authenticated() {
        state.update { AuthorityState(it.connection + 1, it.account + 1) }
    }

    fun kick(owner: ConnectionOwner, reason: SignalingKickReason): Boolean {
        state.update { current -> if (isCurrent(owner)) current.copy(kick = OwnedKick(owner, reason)) else current }
        return currentKick() == reason && state.value.kick?.owner == owner
    }

    private fun currentKick(): SignalingKickReason? =
        state.value.let { current ->
            current.kick?.takeIf { it.owner.account == current.account && it.owner.authentication == authenticationEpoch() }?.reason
        }

    // A forwarding StateFlow preserves synchronous authority checks; asynchronous stateIn projection could replay a stale kick.
    @OptIn(InternalCoroutinesApi::class, ExperimentalForInheritanceCoroutinesApi::class)
    private inner class TerminalState : StateFlow<SignalingKickReason?> {
        override val value: SignalingKickReason? get() = currentKick()
        override val replayCache: List<SignalingKickReason?> get() = listOf(value)

        override suspend fun collect(collector: FlowCollector<SignalingKickReason?>): Nothing {
            var emitted = false
            var previous: SignalingKickReason? = null
            state.collect(
                object : FlowCollector<AuthorityState> {
                    override suspend fun emit(value: AuthorityState) {
                        val current = currentKick()
                        if (!emitted || current != previous) {
                            emitted = true
                            previous = current
                            collector.emit(current)
                        }
                    }
                },
            )
        }
    }
}
