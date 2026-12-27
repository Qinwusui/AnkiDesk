package io.github.ankidesk.feature.session

import androidx.compose.runtime.mutableStateOf
import androidx.compose.ui.Modifier
import androidx.compose.ui.test.ExperimentalTestApi
import androidx.compose.ui.test.onNodeWithContentDescription
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.v2.runComposeUiTest
import io.github.ankidesk.domain.session.RemoteSessionPhase
import io.github.ankidesk.domain.session.RemoteSessionState
import io.github.ankidesk.ui.designsystem.AnkiAppRoot
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import kotlin.test.Test

@OptIn(ExperimentalTestApi::class)
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], qualifiers = "w640dp-h440dp-mdpi")
class SessionLatencyUiTest {
    @Test
    fun iconTogglesTheLiveLatencyReading() =
        runComposeUiTest {
            val state = mutableStateOf(SessionUiState(remote = RemoteSessionState(phase = RemoteSessionPhase.Active)))
            setContent {
                AnkiAppRoot(darkTheme = false) {
                    SessionFloatingToolbar(state.value, sessionStrings(true), null, { intent ->
                        if (intent ==
                            SessionIntent.ToggleLatency
                        ) {
                            state.value = state.value.copy(latencyVisible = !state.value.latencyVisible)
                        }
                    }, Modifier)
                }
            }
            val icon = onNodeWithContentDescription("往返延迟")
            onNodeWithText("往返延迟 · 暂未测得").assertDoesNotExist()
            icon.performClick()
            onNodeWithText("往返延迟 · 暂未测得").assertExists()
            runOnIdle { state.value = state.value.copy(remote = state.value.remote.copy(roundTripTimeMillis = 48)) }
            onNodeWithText("往返延迟 · 48 ms").assertExists()
            icon.performClick()
            onNodeWithText("往返延迟 · 48 ms").assertDoesNotExist()
        }
}
