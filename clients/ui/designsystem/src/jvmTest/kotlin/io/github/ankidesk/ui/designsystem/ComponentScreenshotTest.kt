package io.github.ankidesk.ui.designsystem

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.text.input.rememberTextFieldState
import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import androidx.compose.ui.test.ExperimentalTestApi
import androidx.compose.ui.test.onRoot
import androidx.compose.ui.test.runDesktopComposeUiTest
import androidx.compose.ui.unit.dp
import com.github.takahirom.roborazzi.RoborazziOptions
import io.github.takahirom.roborazzi.captureRoboImage
import kotlin.test.Test

/**
 * Renders the components in both themes. With the recordRoborazziJvm task the images become the
 * reference; with verifyRoborazziJvm a visible difference from the reference fails the test.
 */
@OptIn(ExperimentalTestApi::class)
class ComponentScreenshotTest {
    @Test
    fun lightTheme() = capture(darkTheme = false, name = "components-light")

    @Test
    fun darkTheme() = capture(darkTheme = true, name = "components-dark")

    private fun capture(darkTheme: Boolean, name: String) =
        runDesktopComposeUiTest(width = 360, height = 560) {
            setContent {
                AnkiAppRoot(darkTheme = darkTheme, formFactor = AnkiFormFactor.Desktop) { Samples() }
            }
            onRoot().captureRoboImage("src/jvmTest/screenshots/$name.png", roborazziOptions = OPTIONS)
        }

    private companion object {
        // Text anti-aliasing can differ by a few pixels between runs.
        val OPTIONS = RoborazziOptions(compareOptions = RoborazziOptions.CompareOptions(changeThreshold = 0.01f))
    }
}

@Composable
private fun Samples() {
    Column(
        modifier = Modifier.fillMaxSize().background(AnkiTheme.colors.background).padding(AnkiTheme.dimens.spaceLarge),
        verticalArrangement = Arrangement.spacedBy(AnkiTheme.dimens.spaceMedium),
    ) {
        AnkiText("Title", style = AnkiTheme.typography.title)
        AnkiText("Secondary text", color = AnkiTheme.colors.textSecondary)
        Row(horizontalArrangement = Arrangement.spacedBy(AnkiTheme.dimens.space)) {
            AnkiButton(text = "Enabled", onClick = {})
            AnkiButton(text = "Disabled", onClick = {}, enabled = false)
        }
        AnkiTextField(rememberTextFieldState(), Modifier.width(240.dp), placeholder = "Placeholder")
        AnkiTextField(rememberTextFieldState("Typed text"), Modifier.width(240.dp), accessibilityLabel = "Filled")
        AnkiTextField(rememberTextFieldState("Disabled"), Modifier.width(240.dp), accessibilityLabel = "Disabled", enabled = false)
        Row(horizontalArrangement = Arrangement.spacedBy(AnkiTheme.dimens.spaceMedium)) {
            AnkiSwitch(checked = true, onCheckedChange = {}, accessibilityLabel = "On")
            AnkiSwitch(checked = false, onCheckedChange = {}, accessibilityLabel = "Off")
            AnkiSwitch(checked = true, onCheckedChange = {}, accessibilityLabel = "Disabled", enabled = false)
        }
        AnkiCard { AnkiText("Card content") }
    }
}
