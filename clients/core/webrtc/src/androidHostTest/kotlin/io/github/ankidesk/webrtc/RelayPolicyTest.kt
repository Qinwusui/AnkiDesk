package io.github.ankidesk.webrtc

import kotlin.test.Test
import kotlin.test.assertFalse
import kotlin.test.assertTrue
import kotlin.test.assertEquals
import kotlin.test.assertFailsWith
import kotlin.test.assertNull

class RelayPolicyTest {
    @Test
    fun sharesOneVideoBudgetAcrossTracksAndSimulcastLayers() {
        assertNull(relayVideoBitratePerEncoding(emptyList()))
        assertEquals(5_000_000, relayVideoBitratePerEncoding(listOf(1)))
        assertEquals(2_500_000, relayVideoBitratePerEncoding(listOf(1, 1)))
        assertEquals(1_666_666, relayVideoBitratePerEncoding(listOf(1, 2)))
        for (tracks in 1..20) {
            for (layers in 1..5) {
                val cap = requireNotNull(relayVideoBitratePerEncoding(List(tracks) { layers }))
                check(cap.toLong() * tracks * layers <= 5_000_000)
            }
        }
        assertFailsWith<IllegalArgumentException> { relayVideoBitratePerEncoding(listOf(1, 0)) }
        assertFailsWith<IllegalArgumentException> { relayVideoBitratePerEncoding(listOf(Int.MAX_VALUE, 1)) }
    }

    @Test
    fun rotationRequiresANewKnownSelectedPair() {
        val baseline = setOf("old")
        assertFalse(relayRotationSelectedPairChanged(baseline, setOf("old"), true))
        assertFalse(relayRotationSelectedPairChanged(baseline, setOf("old", "new"), true))
        assertFalse(relayRotationSelectedPairChanged(baseline, emptySet(), true))
        assertFalse(relayRotationSelectedPairChanged(baseline, setOf("new"), null))
        assertTrue(relayRotationSelectedPairChanged(baseline, setOf("new"), true))
        // A new direct path is reported as direct, allowing the relay-only owner to reject it.
        assertTrue(relayRotationSelectedPairChanged(baseline, setOf("new"), false))
    }

    @Test
    fun usesOnlySelectedPairsAndChecksBothEndsWithoutStickyRelayState() {
        val entries = mapOf(
            "direct" to mapOf("localCandidateId" to "host", "remoteCandidateId" to "srflx"),
            "relay" to mapOf("localCandidateId" to "host", "remoteCandidateId" to "turn"),
            "host" to mapOf("candidateType" to "host"),
            "srflx" to mapOf("candidateType" to "srflx"),
            "turn" to mapOf("candidateType" to "relay"),
        )
        fun route(vararg ids: String) = selectedIceUsesRelay(ids.asSequence().map { mapOf("selectedCandidatePairId" to it) }) { entries[it] }
        assertEquals(true, route("relay"))
        assertEquals(false, route("direct"))
        assertEquals(true, route("direct", "relay"))
        assertNull(route("missing"))
        assertNull(route())
    }
}
