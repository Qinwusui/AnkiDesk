package io.github.ankidesk.ui.app

import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.cancelAndJoin
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.flowOf
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import io.github.ankidesk.domain.auth.AccountUser
import io.github.ankidesk.domain.auth.SessionState
import io.github.ankidesk.domain.session.SignalingKickReason
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFailsWith
import kotlin.test.assertFalse
import kotlin.test.assertTrue

@OptIn(ExperimentalCoroutinesApi::class)
class SessionAuthorizationLifecycleTest {
    @Test
    fun signoutAndAccountSwitchTearDownSessionsButSameAccountRefreshDoesNot() =
        runTest {
            val auth = MutableStateFlow<SessionState>(signedIn("first"))
            var cleanups = 0
            val signaling = LifecycleSignaling()
            observeSessionAuthorization(auth, backgroundScope, signaling) { cleanups++ }
            runCurrent()
            assertEquals(0, cleanups)
            assertEquals(1, signaling.authentications)
            assertEquals(true, signaling.connected.value, "Restored/headless sessions must start without a Compose effect")
            auth.value = signedIn("first").copy(currentDeviceId = "registered")
            runCurrent()
            assertEquals(0, cleanups)
            assertEquals(1, signaling.authentications)
            auth.value = SessionState.SignedOut("http://localhost")
            runCurrent()
            assertEquals(1, cleanups)
            auth.value = signedIn("second")
            runCurrent()
            assertEquals(1, cleanups)
            auth.value = signedIn("third")
            runCurrent()
            assertEquals(2, cleanups)
            assertEquals(3, signaling.authentications)
        }

    @Test
    fun loadingDoesNotClearRestoredHostSetupButInitiallySignedOutDoes() =
        runTest {
            val auth = MutableStateFlow<SessionState>(SessionState.Loading)
            var cleanups = 0
            observeSessionAuthorization(auth, backgroundScope, LifecycleSignaling()) { cleanups++ }
            runCurrent()
            assertEquals(0, cleanups)
            auth.value = SessionState.SignedOut("http://localhost")
            runCurrent()
            assertEquals(1, cleanups)
        }

    @Test
    fun loginResetsThenStartsEvenWhenAnEarlyStartWasBlockedByATerminalKick() =
        runTest {
            val auth = MutableStateFlow<SessionState>(SessionState.SignedOut("http://localhost"))
            val signaling = LifecycleSignaling(SignalingKickReason.Replaced)
            observeSessionAuthorization(auth, backgroundScope, signaling) {}
            runCurrent()
            signaling.operations.clear()
            signaling.start()
            auth.value = signedIn("re-authenticated")
            runCurrent()
            assertEquals(true, signaling.connected.value)
            assertEquals(listOf("blocked", "authenticated", "start"), signaling.operations)
        }

    @Test
    fun directAccountSwitchRestartsSignalingWithoutABooleanSignedInChange() =
        runTest {
            val auth = MutableStateFlow<SessionState>(signedIn("first"))
            val signaling = LifecycleSignaling()
            observeSessionAuthorization(auth, backgroundScope, signaling) {}
            runCurrent()
            signaling.start()
            signaling.operations.clear()
            auth.value = signedIn("second")
            runCurrent()
            assertEquals(true, signaling.connected.value)
            assertEquals(listOf("stop", "authenticated", "start"), signaling.operations)
            auth.value = SessionState.SignedOut("http://localhost")
            runCurrent()
            assertEquals(false, signaling.connected.value)
        }

    @Test
    fun explicitSameAccountAuthenticationRestartsButRefreshDoesNot() =
        runTest {
            val auth = MutableStateFlow<SessionState>(signedIn("same"))
            val signaling = LifecycleSignaling()
            observeSessionAuthorization(auth, backgroundScope, signaling) {}
            runCurrent()
            signaling.operations.clear()
            auth.value = signedIn("same").copy(authenticationEpoch = 1L)
            runCurrent()
            assertEquals(listOf("stop", "authenticated", "start"), signaling.operations)
            signaling.operations.clear()
            auth.value = signedIn("same").copy(authenticationEpoch = 1L, currentDeviceId = "registered")
            runCurrent()
            assertEquals(emptyList(), signaling.operations)
        }

    @Test
    fun restoreWaitsForLostCleanupAndObservedLogoutInvalidatesImmediately() =
        runTest {
            val auth = MutableStateFlow<SessionState>(SessionState.SignedOut("http://localhost"))
            val gate = kotlinx.coroutines.CompletableDeferred<Unit>()
            val events = mutableListOf<String>()
            observeSessionAuthorization(
                auth,
                backgroundScope,
                LifecycleSignaling(),
                onStateObserved = { events += "observed:${it::class.simpleName}" },
                onAuthorizationReady = { events += "ready:${it.user.id}" },
            ) {
                gate.await()
                events += "cleaned"
            }
            runCurrent()
            auth.value = signedIn("first")
            runCurrent()
            assertEquals(listOf("observed:SignedOut", "observed:SignedIn"), events)
            gate.complete(Unit)
            runCurrent()
            assertEquals(listOf("observed:SignedOut", "observed:SignedIn", "cleaned", "ready:first"), events)
            auth.value = SessionState.SignedOut("http://localhost")
            runCurrent()
            assertEquals("observed:SignedOut", events[events.lastIndex - 1])
        }

    @Test
    fun returnedJobCompletesOnlyAfterFiniteSourceAndOrderedEffectsFinish() =
        runTest {
            val ready = kotlinx.coroutines.CompletableDeferred<Unit>()
            val job =
                observeSessionAuthorization(
                    flowOf(signedIn("first")),
                    backgroundScope,
                    LifecycleSignaling(),
                    onAuthorizationReady = { ready.await() },
                ) {}
            runCurrent()
            assertFalse(job.isCompleted)
            ready.complete(Unit)
            job.join()
            assertTrue(job.isCompleted)
            assertFalse(job.isCancelled)
        }

    @Test
    fun cancellingReturnedJobStopsObservationAndSuspendedEffectsTogether() =
        runTest {
            val auth = MutableStateFlow<SessionState>(signedIn("first"))
            val observed = mutableListOf<SessionState>()
            val ready = kotlinx.coroutines.CompletableDeferred<Unit>()
            val job =
                observeSessionAuthorization(
                    auth,
                    backgroundScope,
                    LifecycleSignaling(),
                    onStateObserved = { observed += it },
                    onAuthorizationReady = { ready.await() },
                ) {}
            var completions = 0
            job.invokeOnCompletion { completions++ }
            runCurrent()
            job.cancelAndJoin()
            auth.value = SessionState.SignedOut("http://localhost")
            runCurrent()
            assertTrue(job.isCancelled)
            assertEquals(listOf<SessionState>(signedIn("first")), observed)
            assertEquals(1, completions)
        }

    @Test
    fun explicitlyEnabledLiveTestsRequireNamedConfiguration() {
        val error = assertFailsWith<IllegalArgumentException> { requireLiveVariable("REQUIRED", emptyMap()) }
        assertEquals(true, error.message.orEmpty().contains("REQUIRED"))
        assertEquals("configured", requireLiveVariable("REQUIRED", mapOf("REQUIRED" to " configured ")))
    }

    private fun signedIn(id: String) = SessionState.SignedIn(AccountUser(id, "$id@example.com", true, "en"), null, "http://localhost")
}
