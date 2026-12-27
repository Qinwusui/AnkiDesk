package io.github.ankidesk.ui.designsystem

import androidx.compose.foundation.text.input.TextFieldState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import androidx.compose.ui.test.ExperimentalTestApi
import androidx.compose.ui.test.assertIsOff
import androidx.compose.ui.test.assertIsOn
import androidx.compose.ui.test.hasSetTextAction
import androidx.compose.ui.test.isToggleable
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performTextInput
import androidx.compose.ui.test.v2.runComposeUiTest
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import kotlin.test.Test
import kotlin.test.assertEquals

@OptIn(ExperimentalTestApi::class)
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], qualifiers = "w440dp-h760dp-mdpi")
class ComponentBehaviourTest {
    @Test
    fun clickingAButtonCallsOnClickOnce() =
        runComposeUiTest {
            var clicks = 0
            setContent { AnkiAppRoot(darkTheme = false) { AnkiButton(text = "Save", onClick = { clicks++ }) } }
            onNodeWithText("Save").performClick()
            assertEquals(1, clicks)
        }

    @Test
    fun aDisabledButtonIgnoresClicks() =
        runComposeUiTest {
            var clicks = 0
            setContent { AnkiAppRoot(darkTheme = false) { AnkiButton(text = "Save", onClick = { clicks++ }, enabled = false) } }
            onNodeWithText("Save").performClick()
            assertEquals(0, clicks)
        }

    @Test
    fun typingUpdatesTheTextFieldState() =
        runComposeUiTest {
            val state = TextFieldState()
            setContent { AnkiAppRoot(darkTheme = false) { AnkiTextField(state, placeholder = "Email") } }
            onNodeWithText("Email").assertExists()
            onNode(hasSetTextAction()).performTextInput("a@b.c")
            assertEquals("a@b.c", state.text.toString())
        }

    @Test
    fun clickingTheSwitchReportsTheNewValue() =
        runComposeUiTest {
            var checked by mutableStateOf(false)
            setContent {
                AnkiAppRoot(darkTheme = false) { AnkiSwitch(checked, onCheckedChange = { checked = it }, accessibilityLabel = "Sound") }
            }
            onNode(isToggleable()).assertIsOff().performClick()
            onNode(isToggleable()).assertIsOn()
            assertEquals(true, checked)
        }

    @Test
    fun aDisabledSwitchIgnoresClicks() =
        runComposeUiTest {
            var checked by mutableStateOf(false)
            setContent {
                AnkiAppRoot(darkTheme = false) {
                    AnkiSwitch(checked, onCheckedChange = { checked = it }, accessibilityLabel = "Sound", enabled = false)
                }
            }
            onNode(isToggleable()).performClick()
            onNode(isToggleable()).assertIsOff()
            assertEquals(false, checked)
        }
}
