package io.github.ankidesk.host.android

/** Full default display coordinates, including system bars, shared by capture and input. */
internal data class AndroidDisplayGeometry(val width: Int, val height: Int, val rotation: Int) {
    fun x(normalized: Float): Float = normalized.coerceIn(0f, 1f) * (width - 1)

    fun y(normalized: Float): Float = normalized.coerceIn(0f, 1f) * (height - 1)

    fun captureSize(): Pair<Int, Int> {
        val scale = minOf(1f, 1280f / maxOf(width, height))
        return ((width * scale).toInt() / 2 * 2).coerceAtLeast(2) to
            ((height * scale).toInt() / 2 * 2).coerceAtLeast(2)
    }

    companion object
}
