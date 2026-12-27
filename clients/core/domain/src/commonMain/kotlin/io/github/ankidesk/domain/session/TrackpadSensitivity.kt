package io.github.ankidesk.domain.session

object TrackpadSensitivity {
    const val DEFAULT_PERCENT = 100
    const val MIN_PERCENT = 50
    const val MAX_PERCENT = 200
    const val STEP_PERCENT = 25

    fun clamp(value: Int): Int = value.coerceIn(MIN_PERCENT, MAX_PERCENT)

    fun multiplier(value: Int): Float = clamp(value).toFloat() / DEFAULT_PERCENT
}
