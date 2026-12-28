package io.github.ankidesk.session

import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.async
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import io.github.ankidesk.domain.session.*
import kotlin.test.*

@OptIn(ExperimentalCoroutinesApi::class)
class RelayLeaseTest {
    private var elapsed = 1_000L
    private var unix = 1_000_000L
    private var closes = 0
    private val servers = listOf(IceServerConfig(listOf("turns:relay.test:443"), "user", "private"))

    private fun grant(
        sequence: Long = 1,
        id: String = "grant",
        state: RelayState = RelayState.Granted,
        validFor: Int = 60_000,
        expires: Long = unix + 60_000,
        received: Long = elapsed,
        ice: List<IceServerConfig> = servers,
        session: String = "session",
    ) = RelayUpdate(session, sequence, id, state, expires, validFor, ice, 5_000_000, received)

    private fun lease(initial: RelayUpdate = grant()) =
        RelayLease("session", initial, { closes++ }, { elapsed }, { unix }).also { it.start() }

    @Test fun earliestOfAbsoluteAndSleepInclusiveElapsedDeadlineWins() {
        val first = lease(grant(expires = unix + 10_000))
        unix += 10_000
        assertFailsWith<RelayStoppedException> { first.ensureValid() }
        assertEquals(1, closes)
        val second = lease()
        elapsed += 60_000
        unix -= 100_000 // A wall clock rollback cannot lengthen the local lease.
        assertFailsWith<RelayStoppedException> { second.ensureValid() }
        assertEquals(2, closes)
    }

    @Test fun delayedDeliveryCannotRestartTheValidityWindow() {
        assertFailsWith<RelayStoppedException> { lease(grant(validFor = 1_000, received = 0)) }
        assertEquals(1, closes)
    }

    @Test fun rejectsInvalidInitialGrantAndMismatchedDesktop() {
        for (bad in listOf(grant(validFor = 0), grant(validFor = 60_001), grant(sequence = 2),
            grant(id = ""), grant(ice = emptyList()), grant(session = "previous"), grant(state = RelayState.Denied))) {
            assertFailsWith<RelayStoppedException> { lease(bad) }
        }
        assertEquals(7, closes)
    }

    @Test fun renewsOnlyOneOutstandingSequenceAndReleasesTheCurrentGrantOnce() = runTest {
        val bus = FakeSignalingBus()
        val signal = bus.forController()
        val current = lease()
        current.renew(signal)
        current.renew(signal)
        assertEquals(listOf(Triple(2L, RelayAction.Renew, "grant")), bus.relayRequests)
        elapsed += 20_000
        unix += 20_000
        current.apply(grant(sequence = 2, ice = emptyList()), true) { error("No credentials to rotate") }
        current.renew(signal)
        assertEquals(3L, bus.relayRequests.last().first)
        current.release(signal)
        current.release(signal)
        assertEquals(Triple(4L, RelayAction.Release, "grant"), bus.relayRequests.last())
        assertEquals(3, bus.relayRequests.size)
        assertEquals(1, closes)
    }

    @Test fun duplicateOldForeignAndUnsolicitedUpdatesCannotExtendAGrant() = runTest {
        val current = lease()
        elapsed += 59_000
        unix += 59_000
        for (update in listOf(grant(), grant(sequence = 2, id = "other"), grant(sequence = 2, session = "old"), grant(sequence = 2))) {
            current.apply(update, true) { error("Stale rotation") }
        }
        elapsed += 1_000
        assertFailsWith<RelayStoppedException> { current.ensureValid() }
    }

    @Test fun stopOnlyAffectsCurrentGrantAndDoesNotNeedANewerSequence() = runTest {
        val current = lease()
        current.apply(grant(state = RelayState.Stop, id = "previous"), false) { true }
        current.ensureValid()
        assertFailsWith<RelayStoppedException> { current.apply(grant(state = RelayState.Stop), false) { true } }
        current.apply(grant(sequence = 2), false) { error("Must not resurrect a stopped lease") }
        assertFailsWith<RelayStoppedException> { current.ensureValid() }
        assertEquals(1, closes)
    }

    @Test fun denialOnlyMatchesOutstandingControllerRenewal() = runTest {
        val current = lease()
        current.apply(grant(sequence = 2, state = RelayState.Denied, id = ""), true) { true }
        current.ensureValid()
        current.renew(FakeSignalingBus().forController())
        assertFailsWith<RelayStoppedException> {
            current.apply(grant(sequence = 2, state = RelayState.Denied, id = ""), true) { true }
        }
    }

    @Test fun rotationUsesOnlyFreshCurrentCredentialsAndFailsClosed() = runTest {
        val current = lease()
        elapsed += 20_000
        unix += 20_000
        var installed: List<IceServerConfig>? = null
        current.apply(grant(sequence = 2), false) { installed = it; true }
        assertEquals(servers, installed)
        assertFailsWith<RelayStoppedException> { current.apply(grant(sequence = 3), false) { false } }
        assertEquals(1, closes)
    }

    @Test fun stopDoesNotWaitForAHangingNativeRotation() = runTest {
        val current = lease()
        val installed = CompletableDeferred<Unit>()
        val rotation = backgroundScope.async {
            current.apply(grant(sequence = 2), false) {
                installed.complete(Unit)
                CompletableDeferred<Boolean>().await()
            }
        }
        runCurrent()
        installed.await()
        assertFailsWith<RelayStoppedException> { current.apply(grant(state = RelayState.Stop), false) { true } }
        assertEquals(1, closes)
        rotation.cancel()
    }

    @Test fun expiredLeaseCannotBeRevivedByALateRenewal() = runTest {
        val current = lease()
        elapsed += 60_000
        unix += 60_000
        assertFailsWith<RelayStoppedException> { current.apply(grant(sequence = 2), false) { true } }
        assertEquals(1, closes)
    }
}
