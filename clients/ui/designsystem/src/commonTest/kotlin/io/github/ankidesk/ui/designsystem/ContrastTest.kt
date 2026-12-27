package io.github.ankidesk.ui.designsystem

import androidx.compose.ui.graphics.Color
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertTrue

class ContrastTest {
    @Test
    fun blackOnWhiteIsTwentyOne() {
        assertEquals(21f, contrastRatio(Color.Black, Color.White), 0.01f)
    }

    @Test
    fun sameColourIsOne() {
        assertEquals(1f, contrastRatio(Color.Red, Color.Red), 0.001f)
    }

    @Test
    fun lightPaletteMeetsWcagAa() = assertPaletteMeetsAa("light", LightAnkiColors)

    @Test
    fun darkPaletteMeetsWcagAa() = assertPaletteMeetsAa("dark", DarkAnkiColors)

    private fun assertPaletteMeetsAa(name: String, c: AnkiColors) {
        // Body text needs 4.5:1. Graphical elements such as the border of a focused control need 3:1.
        val text =
            listOf(
                "textPrimary on background" to (c.textPrimary to c.background),
                "textPrimary on surface" to (c.textPrimary to c.surface),
                "textSecondary on background" to (c.textSecondary to c.background),
                "textSecondary on surface" to (c.textSecondary to c.surface),
                "onPrimary on primary" to (c.onPrimary to c.primary),
                "primary on surface" to (c.primary to c.surface),
                "primary on background" to (c.primary to c.background),
                "success on surface" to (c.success to c.surface),
                "warning on surface" to (c.warning to c.surface),
                "danger on surface" to (c.danger to c.surface),
            )
        for ((label, pair) in text) {
            val ratio = contrastRatio(pair.first, pair.second)
            assertTrue(ratio >= 4.5f, "$name: $label is $ratio, needs 4.5")
        }
    }
}
