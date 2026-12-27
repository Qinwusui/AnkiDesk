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
    val rail: Color = surface,
    val surfaceHover: Color = surface,
    val surfaceInput: Color = background,
    val borderStrong: Color = border,
    val accentTint: Color = primary.copy(alpha = 0.12f),
    val accentBorder: Color = primary.copy(alpha = 0.35f),
    val dangerSurface: Color = danger.copy(alpha = 0.12f),
    val dangerFill: Color = danger,
)

val LightAnkiColors =
    AnkiColors(
        background = Color(0xFFF3F5F7),
        surface = Color(0xFFFFFFFF),
        border = Color(0xFFE2E7EB),
        textPrimary = Color(0xFF111619),
        textSecondary = Color(0xFF55626B),
        primary = Color(0xFF0C746C),
        onPrimary = Color(0xFFFFFFFF),
        success = Color(0xFF15803D),
        warning = Color(0xFFB45309),
        danger = Color(0xFFC81E1E),
        isDark = false,
        rail = Color(0xFFF8F9FA),
        surfaceHover = Color(0xFFF5F7F9),
        surfaceInput = Color(0xFFF1F4F6),
        borderStrong = Color(0xFFCDD5DC),
        accentTint = Color(0xFFE7F5F3),
        accentBorder = Color(0xFFA8DCD6),
        dangerSurface = Color(0xFFFDECEC),
        dangerFill = Color(0xFFC81E1E),
    )

val DarkAnkiColors =
    AnkiColors(
        background = Color(0xFF0D0F12),
        surface = Color(0xFF16191E),
        border = Color(0xFF242931),
        textPrimary = Color(0xFFEDF1F2),
        textSecondary = Color(0xFF939FA6),
        primary = Color(0xFF14B8A6),
        onPrimary = Color(0xFF041A18),
        success = Color(0xFF22C55E),
        warning = Color(0xFFF59E0B),
        danger = Color(0xFFF87171),
        isDark = true,
        rail = Color(0xFF111317),
        surfaceHover = Color(0xFF1C2026),
        surfaceInput = Color(0xFF101317),
        borderStrong = Color(0xFF323944),
        accentTint = Color(0xFF102827),
        accentBorder = Color(0xFF1D5A54),
        dangerSurface = Color(0xFF2B1314),
        dangerFill = Color(0xFFDC2626),
    )
