package io.github.ankidesk.ui.app

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.InternalForInheritanceCoroutinesApi
import kotlinx.coroutines.Job
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.coroutineScope
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.launch
import io.github.ankidesk.domain.auth.SessionState
import io.github.ankidesk.domain.session.SignalingService

/** One ordered effect owner, with invalidation observation that can outlive effects during Exit. */
internal fun observeSessionAuthorization(
    authStates: Flow<SessionState>,
    scope: CoroutineScope,
    signaling: SignalingService,
    onStateObserved: (SessionState) -> Unit = {},
    onAuthorizationReady: suspend (SessionState.SignedIn) -> Unit = {},
    onAuthorizationLost: suspend () -> Unit,
): Job {
    var effects: Job? = null
    val observation =
        scope.launch(start = CoroutineStart.UNDISPATCHED) {
            coroutineScope {
                val pending = Channel<SessionState>(Channel.CONFLATED)
                effects =
                    launch(start = CoroutineStart.UNDISPATCHED) {
                        var authorizedIdentity: Triple<String, String, Long>? = null
                        for (auth in pending) {
                            if (auth != SessionState.Loading) {
                                val identity =
                                    (auth as? SessionState.SignedIn)?.let {
                                        Triple(
                                            it.serverUrl,
                                            it.user.id,
                                            it.authenticationEpoch,
                                        )
                                    }
                                if (identity == null || (authorizedIdentity != null && identity != authorizedIdentity)) {
                                    onAuthorizationLost()
                                    signaling.stop()
                                }
                                if (identity != null && identity != authorizedIdentity) {
                                    signaling.onAccountAuthenticated()
                                    signaling.start()
                                    onAuthorizationReady(auth)
                                }
                                authorizedIdentity = identity
                            }
                        }
                    }
                try {
                    authStates.collect { auth ->
                        onStateObserved(auth)
                        pending.send(auth)
                    }
                } finally {
                    pending.close()
                }
            }
        }
    return SessionAuthorizationJob(observation) { effects?.cancelAndJoin() }
}

/** Stop cleanup/start/restore effects while retaining only the lightweight invalidation producer. */
internal suspend fun Job.stopSessionAuthorizationEffects() {
    if (this is SessionAuthorizationJob) stopEffects() else cancelAndJoin()
}

// Delegate the complete Job contract to its library-owned instance; only add the effect-stop phase.
// Cancellation, completion and context behavior are covered by the returned-Job lifecycle tests.
@OptIn(InternalForInheritanceCoroutinesApi::class)
private class SessionAuthorizationJob(private val observation: Job, private val stopOrderedEffects: suspend () -> Unit) :
    Job by observation {
    suspend fun stopEffects() = stopOrderedEffects()
}
