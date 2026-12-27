package io.github.ankidesk.webrtc

import kotlin.math.roundToInt

private const val MILLIS_PER_SECOND = 1_000

internal fun selectedIceRoundTripMillis(transport: Sequence<Map<String, Any?>>, candidatePair: (String) -> Map<String, Any?>?): Int? =
    transport.firstNotNullOfOrNull { stats ->
        val selectedId = stats["selectedCandidatePairId"] as? String ?: return@firstNotNullOfOrNull null
        val pair = candidatePair(selectedId) ?: return@firstNotNullOfOrNull null
        val seconds = (pair["currentRoundTripTime"] as? Number)?.toDouble() ?: return@firstNotNullOfOrNull null
        val millis = seconds * MILLIS_PER_SECOND
        millis.takeIf { it in 0.0..Int.MAX_VALUE.toDouble() }?.roundToInt()
    }
