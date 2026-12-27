package io.github.ankidesk.webrtc

import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertNull

class IceRoundTripTimeTest {
    @Test
    fun usesOnlyTheSelectedPairAndConvertsSecondsToMilliseconds() {
        val pairs =
            mapOf(
                "previous" to mapOf("currentRoundTripTime" to 0.900),
                "selected" to mapOf("currentRoundTripTime" to 0.0476),
            )
        assertEquals(48, selectedIceRoundTripMillis(sequenceOf(mapOf("selectedCandidatePairId" to "selected")), pairs::get))
        assertNull(selectedIceRoundTripMillis(sequenceOf(emptyMap()), pairs::get))
    }

    @Test
    fun unavailableSampleIsDistinctFromARealSubMillisecondRoundTrip() {
        val transport = sequenceOf(mapOf("selectedCandidatePairId" to "active"))
        assertNull(selectedIceRoundTripMillis(transport) { null })
        assertNull(selectedIceRoundTripMillis(transport) { mapOf("currentRoundTripTime" to Double.NaN) })
        assertEquals(0, selectedIceRoundTripMillis(transport) { mapOf("currentRoundTripTime" to 0.0001) })
    }
}
