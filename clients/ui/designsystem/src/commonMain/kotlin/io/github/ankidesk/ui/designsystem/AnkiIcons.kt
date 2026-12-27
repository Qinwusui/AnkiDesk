package io.github.ankidesk.ui.designsystem

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.layout.size
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.DrawScope
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import kotlin.math.PI
import kotlin.math.cos
import kotlin.math.sin

enum class AnkiIconType {
    Windows,
    MacOs,
    Android,
    Ios,
    Grid,
    Plug,
    Settings,
    Copy,
    Check,
    Refresh,
    List,
    Connect,
    Globe,
    Sun,
    Moon,
    FolderOpen,
    Shield,
    Close,
    Trash,
    Keyboard,
    Touchpad,
    Hand,
    Clipboard,
    Display,
    FileUp,
    Disconnect,
    Back,
    Home,
    Recents,
    Logout,
    Transfer,
    Pause,
    Play,
}

@Composable
fun AnkiIcon(
    type: AnkiIconType,
    modifier: Modifier = Modifier,
    tint: Color = AnkiTheme.colors.textPrimary,
    size: Dp = 18.dp,
    strokeDp: Float = 1.6f,
) {
    Canvas(modifier.size(size)) {
        val u = this.size.minDimension / 24f
        val stroke = Stroke(width = strokeDp * u, cap = StrokeCap.Round, join = StrokeJoin.Round)
        drawIconGlyph(type, tint, u, stroke)
    }
}

private fun DrawScope.drawIconGlyph(type: AnkiIconType, color: Color, u: Float, s: Stroke) {
    fun rr(x: Float, y: Float, w: Float, h: Float, r: Float) {
        drawRoundRect(color, Offset(x * u, y * u), Size(w * u, h * u), CornerRadius(r * u, r * u), style = s)
    }
    fun seg(x1: Float, y1: Float, x2: Float, y2: Float) {
        drawLine(color, Offset(x1 * u, y1 * u), Offset(x2 * u, y2 * u), strokeWidth = s.width, cap = StrokeCap.Round)
    }
    fun circ(cx: Float, cy: Float, r: Float, fill: Boolean = false) {
        if (fill) drawCircle(color, r * u, Offset(cx * u, cy * u))
        else drawCircle(color, r * u, Offset(cx * u, cy * u), style = s)
    }

    when (type) {
        AnkiIconType.Windows, AnkiIconType.Grid -> {
            val r = if (type == AnkiIconType.Windows) 1.0f else 1.8f
            rr(3.5f, 3.5f, 7f, 7f, r)
            rr(13.5f, 3.5f, 7f, 7f, r)
            rr(3.5f, 13.5f, 7f, 7f, r)
            rr(13.5f, 13.5f, 7f, 7f, r)
        }
        AnkiIconType.MacOs, AnkiIconType.Display -> {
            rr(3f, 4f, 18f, 12.5f, 2f)
            seg(8f, 20f, 16f, 20f)
            seg(12f, 16.5f, 12f, 20f)
        }
        AnkiIconType.Android -> {
            val p =
                Path().apply {
                    moveTo(6.5f * u, 11.5f * u)
                    cubicTo(6.5f * u, 5.5f * u, 17.5f * u, 5.5f * u, 17.5f * u, 11.5f * u)
                    lineTo(17.5f * u, 17f * u)
                    lineTo(6.5f * u, 17f * u)
                    close()
                }
            drawPath(p, color, style = s)
            seg(8.5f, 7f, 7f, 4.5f)
            seg(15.5f, 7f, 17f, 4.5f)
            seg(6.5f, 12f, 17.5f, 12f)
            circ(9.6f, 10.1f, 0.7f, fill = true)
            circ(14.4f, 10.1f, 0.7f, fill = true)
        }
        AnkiIconType.Ios -> {
            rr(6.5f, 2.5f, 11f, 19f, 2.5f)
            seg(10.5f, 5.5f, 13.5f, 5.5f)
            seg(11f, 18.2f, 13f, 18.2f)
        }
        AnkiIconType.Plug -> {
            seg(12f, 20.5f, 12f, 16f)
            seg(9f, 7f, 9f, 3.8f)
            seg(15f, 7f, 15f, 3.8f)
            rr(6.5f, 7f, 11f, 8.5f, 4.2f)
        }
        AnkiIconType.Settings -> {
            circ(12f, 12f, 3f)
            circ(12f, 12f, 7.2f)
            for (i in 0 until 8) {
                val a = i * PI / 4.0
                seg(
                    12f + (cos(a) * 7.2).toFloat(),
                    12f + (sin(a) * 7.2).toFloat(),
                    12f + (cos(a) * 9.6).toFloat(),
                    12f + (sin(a) * 9.6).toFloat(),
                )
            }
        }
        AnkiIconType.Copy -> {
            rr(9f, 9f, 11f, 11f, 2f)
            val p =
                Path().apply {
                    moveTo(5f * u, 15f * u)
                    lineTo(3.8f * u, 15f * u)
                    lineTo(3.8f * u, 3.8f * u)
                    lineTo(15f * u, 3.8f * u)
                    lineTo(15f * u, 5f * u)
                }
            drawPath(p, color, style = s)
        }
        AnkiIconType.Check -> {
            seg(5f, 12.5f, 9.4f, 16.9f)
            seg(9.4f, 16.9f, 19f, 7.2f)
        }
        AnkiIconType.Refresh -> {
            drawArc(
                color = color,
                startAngle = -35f,
                sweepAngle = -295f,
                useCenter = false,
                topLeft = Offset(4.4f * u, 4.4f * u),
                size = Size(15.2f * u, 15.2f * u),
                style = s,
            )
            seg(19.6f, 5.2f, 19.6f, 10.6f)
            seg(14.6f, 10.6f, 19.6f, 10.6f)
        }
        AnkiIconType.List -> {
            seg(8f, 6.5f, 20f, 6.5f)
            seg(8f, 12f, 20f, 12f)
            seg(8f, 17.5f, 20f, 17.5f)
            circ(4.2f, 6.5f, 0.8f, fill = true)
            circ(4.2f, 12f, 0.8f, fill = true)
            circ(4.2f, 17.5f, 0.8f, fill = true)
        }
        AnkiIconType.Connect -> {
            seg(7f, 17f, 17f, 7f)
            seg(9.2f, 7f, 17f, 7f)
            seg(17f, 7f, 17f, 14.8f)
        }
        AnkiIconType.Globe -> {
            circ(12f, 12f, 8.5f)
            seg(3.8f, 12f, 20.2f, 12f)
            drawOval(color, Offset(8.2f * u, 3.5f * u), Size(7.6f * u, 17f * u), style = s)
        }
        AnkiIconType.Sun -> {
            circ(12f, 12f, 4f)
            for (i in 0 until 8) {
                val a = i * PI / 4.0
                seg(
                    12f + (cos(a) * 6.8).toFloat(),
                    12f + (sin(a) * 6.8).toFloat(),
                    12f + (cos(a) * 9.2).toFloat(),
                    12f + (sin(a) * 9.2).toFloat(),
                )
            }
        }
        AnkiIconType.Moon -> {
            drawArc(
                color = color,
                startAngle = 40f,
                sweepAngle = 250f,
                useCenter = false,
                topLeft = Offset(4.5f * u, 4.5f * u),
                size = Size(15f * u, 15f * u),
                style = s,
            )
            seg(12.2f, 6.8f, 15.8f, 15.5f)
        }
        AnkiIconType.FolderOpen -> {
            val p =
                Path().apply {
                    moveTo(3.5f * u, 17.5f * u)
                    lineTo(3.5f * u, 6f * u)
                    lineTo(9.5f * u, 6f * u)
                    lineTo(11.3f * u, 8f * u)
                    lineTo(20f * u, 8f * u)
                    lineTo(20f * u, 18f * u)
                    close()
                }
            drawPath(p, color, style = s)
        }
        AnkiIconType.Shield -> {
            val p =
                Path().apply {
                    moveTo(12f * u, 3.2f * u)
                    lineTo(19f * u, 6f * u)
                    lineTo(19f * u, 12f * u)
                    quadraticTo(19f * u, 17.5f * u, 12f * u, 20.6f * u)
                    quadraticTo(5f * u, 17.5f * u, 5f * u, 12f * u)
                    lineTo(5f * u, 6f * u)
                    close()
                }
            drawPath(p, color, style = s)
            seg(9.2f, 12f, 11.3f, 14.1f)
            seg(11.3f, 14.1f, 15.2f, 9.9f)
        }
        AnkiIconType.Close, AnkiIconType.Disconnect -> {
            seg(6.5f, 6.5f, 17.5f, 17.5f)
            seg(17.5f, 6.5f, 6.5f, 17.5f)
        }
        AnkiIconType.Trash -> {
            seg(4.5f, 6.5f, 19.5f, 6.5f)
            rr(9.2f, 3.8f, 5.6f, 2.7f, 0.8f)
            rr(6.8f, 6.5f, 10.4f, 13.8f, 1.8f)
        }
        AnkiIconType.Keyboard -> {
            rr(2.8f, 6f, 18.4f, 12f, 2f)
            circ(6.8f, 10f, 0.7f, fill = true)
            circ(10.3f, 10f, 0.7f, fill = true)
            circ(13.7f, 10f, 0.7f, fill = true)
            circ(17.2f, 10f, 0.7f, fill = true)
            seg(7.5f, 14.2f, 16.5f, 14.2f)
        }
        AnkiIconType.Touchpad -> {
            rr(3.2f, 4.5f, 17.6f, 15f, 2.5f)
            seg(3.2f, 14f, 20.8f, 14f)
            seg(12f, 14f, 12f, 19.5f)
        }
        AnkiIconType.Hand -> {
            rr(7.5f, 9f, 9f, 10.5f, 4f)
            seg(9f, 9f, 9f, 5f)
            seg(12f, 9f, 12f, 4f)
            seg(15f, 9f, 15f, 5.5f)
        }
        AnkiIconType.Clipboard -> {
            rr(8.5f, 3.5f, 7f, 3.2f, 1f)
            rr(5f, 5.2f, 14f, 15.3f, 1.8f)
        }
        AnkiIconType.FileUp -> {
            rr(5f, 3.5f, 14f, 17f, 2f)
            seg(12f, 16.2f, 12f, 10.5f)
            seg(9.5f, 13f, 12f, 10.5f)
            seg(14.5f, 13f, 12f, 10.5f)
        }
        AnkiIconType.Back -> {
            seg(14.5f, 6.5f, 9f, 12f)
            seg(9f, 12f, 14.5f, 17.5f)
        }
        AnkiIconType.Home -> {
            val p =
                Path().apply {
                    moveTo(4f * u, 10.5f * u)
                    lineTo(12f * u, 4f * u)
                    lineTo(20f * u, 10.5f * u)
                    lineTo(20f * u, 19.5f * u)
                    lineTo(4f * u, 19.5f * u)
                    close()
                }
            drawPath(p, color, style = s)
        }
        AnkiIconType.Recents -> rr(5.5f, 5.5f, 13f, 13f, 2f)
        AnkiIconType.Logout -> {
            val p =
                Path().apply {
                    moveTo(9f * u, 20f * u)
                    lineTo(4.5f * u, 20f * u)
                    lineTo(4.5f * u, 4f * u)
                    lineTo(9f * u, 4f * u)
                }
            drawPath(p, color, style = s)
            seg(10f, 12f, 20f, 12f)
            seg(16f, 7.5f, 20.5f, 12f)
            seg(16f, 16.5f, 20.5f, 12f)
        }
        AnkiIconType.Transfer -> {
            seg(6f, 7.5f, 18.5f, 7.5f)
            seg(15f, 4.5f, 18.5f, 7.5f)
            seg(15f, 10.5f, 18.5f, 7.5f)
            seg(18f, 16.5f, 5.5f, 16.5f)
            seg(9f, 13.5f, 5.5f, 16.5f)
            seg(9f, 19.5f, 5.5f, 16.5f)
        }
        AnkiIconType.Pause -> {
            rr(6.5f, 5f, 3.8f, 14f, 1f)
            rr(13.7f, 5f, 3.8f, 14f, 1f)
        }
        AnkiIconType.Play -> {
            val p =
                Path().apply {
                    moveTo(7.5f * u, 5.5f * u)
                    lineTo(18.5f * u, 12f * u)
                    lineTo(7.5f * u, 18.5f * u)
                    close()
                }
            drawPath(p, color, style = s)
        }
    }
}
