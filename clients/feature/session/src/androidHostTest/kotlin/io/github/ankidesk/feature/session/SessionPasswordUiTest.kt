package io.github.ankidesk.feature.session

import androidx.compose.runtime.mutableStateOf
import androidx.compose.ui.test.ExperimentalTestApi
import androidx.compose.ui.test.assertIsNotEnabled
import androidx.compose.ui.test.onNodeWithContentDescription
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performTextInput
import androidx.compose.ui.test.v2.runComposeUiTest
import io.github.ankidesk.domain.session.RemoteSessionPhase
import io.github.ankidesk.domain.session.RemoteSessionState
import io.github.ankidesk.ui.designsystem.AnkiAppRoot
import org.junit.runner.RunWith
import org.robolectric.RobolectricTestRunner
import org.robolectric.annotation.Config
import kotlin.test.Test
import kotlin.test.assertEquals

@OptIn(ExperimentalTestApi::class)
@RunWith(RobolectricTestRunner::class)
@Config(sdk = [35], qualifiers = "w600dp-h540dp-mdpi")
class SessionPasswordUiTest {
    @Test
    fun connectionErrorsNeverDisplayRawNetworkDetails() =
        runComposeUiTest {
            val detail = "Failed: https://internal.example:8443/private"
            val state = SessionUiState(remote = RemoteSessionState(phase = RemoteSessionPhase.Failed, errorMessage = detail))
            setContent {
                AnkiAppRoot(darkTheme = false) { SessionStatusCard(state, sessionStrings(false), {}) }
            }
            onNodeWithText("Remote session failed").assertExists()
            onNodeWithText("internal.example", substring = true).assertDoesNotExist()
        }

    @Test
    fun wrongPasswordRequiresFreshInputAndCanOptIntoRememberingIt() =
        runComposeUiTest {
            val state =
                SessionUiState(
                    remote = RemoteSessionState(sessionId = "failed", phase = RemoteSessionPhase.Failed, passwordRejected = true),
                )
            var submitted: Pair<String, Boolean>? = null
            setContent {
                AnkiAppRoot(darkTheme = false) {
                    SessionStatusCard(state, sessionStrings(false), {}, true) { password, remember, _ -> submitted = password to remember }
                }
            }
            onNodeWithText("Incorrect connection password. Please enter it again.").assertExists()
            onNodeWithText("Retry").assertIsNotEnabled()
            onNodeWithContentDescription("Connection password").performTextInput("replacement-test-password")
            onNodeWithContentDescription("Remember connection password").performClick()
            onNodeWithText("Retry").performClick()
            runOnIdle { assertEquals("replacement-test-password" to true, submitted) }
        }

    @Test
    fun hostBusyCodeDisabledAndSavedPasswordClearedShowGuidance() =
        runComposeUiTest {
            val strings = sessionStrings(true)
            val failed = RemoteSessionState(phase = RemoteSessionPhase.Failed)
            val remote = mutableStateOf(failed.copy(sessionId = "busy", hostBusy = true))
            setContent {
                AnkiAppRoot(darkTheme = false) {
                    SessionStatusCard(SessionUiState(remote = remote.value), strings, {})
                }
            }
            onNodeWithText(strings.hostBusy).assertExists()
            runOnIdle { remote.value = failed.copy(sessionId = "off", codeDisabled = true) }
            onNodeWithText(strings.codeDisabled).assertExists()
            runOnIdle { remote.value = failed.copy(sessionId = "cleared", savedPasswordCleared = true) }
            onNodeWithText(strings.savedPasswordCleared).assertExists()
        }
}
