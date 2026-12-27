package io.github.ankidesk.feature.session

import androidx.compose.ui.input.key.Key
import kotlin.test.Test
import kotlin.test.assertEquals

class IosKeyTest {
    @Test fun physicalKeyboardHidValues() {
        assertEquals(4, Key.A.keyCode.toInt())
        assertEquals(0x28, Key.Enter.keyCode.toInt())
        assertEquals(0xE3, Key.MetaLeft.keyCode.toInt())
    }
}
