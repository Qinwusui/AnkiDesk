package io.github.ankidesk.ui.designsystem

import androidx.compose.runtime.Immutable
import androidx.compose.ui.graphics.Color

/** Semantic colour tokens. Components read these, never raw colours. */
@Immutable
data class AnkiColors(
    val background: Color,
    val surface: Color,
    val border: Color,
    val textPrimary: Color,
    val textSecondary: Color,
    val primary: Color,
    val onPrimary: Color,
    val success: Color,
    val warning: Color,
    val danger: Color,
    val isDark: Boolean,
)

val LightAnkiColors =
    AnkiColors(
        background = Color(0xFFF4F7F7),
        surface = Color(0xFFFFFFFF),
        border = Color(0xFFDCE5E4),
        textPrimary = Color(0xFF0F1F1D),
        textSecondary = Color(0xFF4B5F5C),
        primary = Color(0xFF0F766E),
        onPrimary = Color(0xFFFFFFFF),
        success = Color(0xFF15803D),
        warning = Color(0xFFB45309),
        danger = Color(0xFFB91C1C),
        isDark = false,
    )

val DarkAnkiColors =
    AnkiColors(
        background = Color(0xFF0C1413),
        surface = Color(0xFF15201F),
        border = Color(0xFF2A3A38),
        textPrimary = Color(0xFFE6F0EE),
        textSecondary = Color(0xFF9DB2AF),
        primary = Color(0xFF2DD4BF),
        onPrimary = Color(0xFF04201D),
        success = Color(0xFF4ADE80),
        warning = Color(0xFFFBBF24),
        danger = Color(0xFFF87171),
        isDark = true,
    )
