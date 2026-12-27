package io.github.ankidesk.ui.designsystem

import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.tween
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.Composable
import androidx.compose.runtime.Immutable
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalInspectionMode
import kotlin.math.PI
import kotlin.math.sin

@Immutable
private data class ParticleMote(
    val xFrac: Float,
    val yFrac: Float,
    val radius: Float,
    val cycles: Int,
    val swayAmp: Float,
    val swayCycles: Int,
    val phase: Float,
    val alpha: Float,
    val accent: Boolean,
)

private const val DEFAULT_PARTICLE_COUNT = 26
private const val LOOP_DURATION_MS = 48_000

private val defaultMotes: List<ParticleMote> =
    List(DEFAULT_PARTICLE_COUNT) { idx ->
        val seed = (idx * 37 + 13) % 100
        val depth = ((idx * 73) % 100) / 100f
        ParticleMote(
            xFrac = ((idx * 41 + 7) % 100) / 100f,
            yFrac = ((idx * 29 + 19) % 100) / 100f,
            radius = 2.4f + depth * 3.8f,
            cycles = 1 + (idx % 2),
            swayAmp = 0.008f + (seed / 100f) * 0.014f,
            swayCycles = 3 + (idx % 3),
            phase = (idx * 0.9f) % (2f * PI.toFloat()),
            alpha = 0.14f + depth * 0.24f,
            accent = idx % 4 == 0,
        )
    }

/**
 * Always-on medium-density soft-focus particle backdrop rendered underneath 100% opaque matte cards.
 * Never placed inside the standalone remote video screen.
 */
@Composable
fun AnkiParticleBackground(modifier: Modifier = Modifier, content: @Composable BoxScope.() -> Unit) {
    val colors = AnkiTheme.colors
    val inspect = LocalInspectionMode.current
    val transition = if (!inspect) rememberInfiniteTransition(label = "ankidesk-particles") else null
    val progress =
        transition?.animateFloat(
            initialValue = 0f,
            targetValue = 1f,
            animationSpec =
                infiniteRepeatable(
                    animation = tween(durationMillis = LOOP_DURATION_MS, easing = LinearEasing),
                    repeatMode = RepeatMode.Restart,
                ),
            label = "ankidesk-particles-progress",
        )
    val baseColor = if (colors.isDark) Color(0xFFD6F4F0) else Color(0xFF52767A)
    val accentColor = if (colors.isDark) Color(0xFF2DD4BF) else Color(0xFF0C746C)

    Box(modifier.fillMaxSize().background(colors.background)) {
        Canvas(Modifier.fillMaxSize()) {
            val t = progress?.value ?: 0f
            val twoPi = (2.0 * PI).toFloat()
            val w = size.width
            val h = size.height
            for (m in defaultMotes) {
                val y = ((m.yFrac + t * m.cycles) % 1f) * h
                val sway = sin(t * twoPi * m.swayCycles + m.phase) * m.swayAmp * w
                val x = (m.xFrac * w + sway + w) % w
                val tint = if (m.accent) accentColor else baseColor
                val r = m.radius * density
                val center = Offset(x, y)
                drawCircle(color = tint.copy(alpha = m.alpha * 0.30f), radius = r * 1.15f, center = center)
                drawCircle(color = tint.copy(alpha = m.alpha), radius = r * 0.48f, center = center)
            }
        }
        content()
    }
}
