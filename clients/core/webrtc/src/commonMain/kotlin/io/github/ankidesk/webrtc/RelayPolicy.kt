package io.github.ankidesk.webrtc

internal const val MAX_RELAY_VIDEO_BPS = 5_000_000

internal fun isTurnUrl(url: String): Boolean =
    url.startsWith("turn:", ignoreCase = true) || url.startsWith("turns:", ignoreCase = true)

// Include every encoding, including currently inactive layers, so enabling a layer
// cannot multiply the session budget. Integer division deliberately rounds down.
internal fun relayVideoBitratePerEncoding(encodingCounts: List<Int>): Int? {
    if (encodingCounts.isEmpty()) return null
    require(encodingCounts.all { it > 0 }) { "Video sender has no configurable encoding" }
    val count = encodingCounts.sumOf { it.toLong() }
    require(count <= MAX_RELAY_VIDEO_BPS) { "Too many video encodings" }
    return MAX_RELAY_VIDEO_BPS / count.toInt()
}

internal fun selectedIceUsesRelay(
    transports: Sequence<Map<String, Any?>>,
    stats: (String) -> Map<String, Any?>?,
): Boolean? {
    val pairs = transports.mapNotNull { (it["selectedCandidatePairId"] as? String)?.let(stats) }.toList()
    if (pairs.isEmpty()) return null
    var unknown = false
    for (pair in pairs) {
        for (key in listOf("localCandidateId", "remoteCandidateId")) {
            val candidate = (pair[key] as? String)?.let(stats)
            val type = candidate?.get("candidateType") as? String
            if (type == "relay") return true
            if (type == null) unknown = true
        }
    }
    return if (unknown) null else false
}

internal fun relayRotationSelectedPairChanged(baseline: Set<String>, selected: Set<String>, usingRelay: Boolean?): Boolean =
    usingRelay != null && selected.isNotEmpty() && selected.none { it in baseline }
