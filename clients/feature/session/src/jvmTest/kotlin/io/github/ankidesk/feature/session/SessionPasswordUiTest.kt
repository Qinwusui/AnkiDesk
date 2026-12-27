package io.github.ankidesk.feature.session

import androidx.compose.ui.test.ExperimentalTestApi
import androidx.compose.ui.test.assertIsNotEnabled
import androidx.compose.ui.test.onNodeWithContentDescription
import androidx.compose.ui.test.onNodeWithText
import androidx.compose.ui.test.performClick
import androidx.compose.ui.test.performTextInput
import androidx.compose.ui.test.runDesktopComposeUiTest
import io.github.ankidesk.domain.session.RemoteSessionPhase
import io.github.ankidesk.domain.session.RemoteSessionState
import io.github.ankidesk.ui.designsystem.AnkiAppRoot
import kotlin.test.Test
import kotlin.test.assertEquals

@OptIn(ExperimentalTestApi::class)
class SessionPasswordUiTest {
    @Test
    fun connectionErrorsNeverDisplayRawNetworkDetails() =
        runDesktopComposeUiTest(width = 600, height = 540) {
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
        runDesktopComposeUiTest(width = 600, height = 540) {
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
        runDesktopComposeUiTest(width = 600, height = 540) {
            val strings = sessionStrings(true)
            setContent {
                AnkiAppRoot(darkTheme = false) {
                    SessionStatusCard(
                        SessionUiState(remote = RemoteSessionState(sessionId = "busy", phase = RemoteSessionPhase.Failed, hostBusy = true)),
                        strings,
                        {},
                    )
                }
            }
            onNodeWithText(strings.hostBusy).assertExists()

            setContent {
                AnkiAppRoot(darkTheme = false) {
                    SessionStatusCard(
                        SessionUiState(remote = RemoteSessionState(sessionId = "off", phase = RemoteSessionPhase.Failed, codeDisabled = true)),
                        strings,
                        {},
                    )
                }
            }
            onNodeWithText(strings.codeDisabled).assertExists()

            setContent {
                AnkiAppRoot(darkTheme = false) {
                    SessionStatusCard(
                        SessionUiState(
                            remote = RemoteSessionState(sessionId = "cleared", phase = RemoteSessionPhase.Failed, savedPasswordCleared = true),
                        ),
                        strings,
                        {},
                    )
                }
            }
            onNodeWithText(strings.savedPasswordCleared).assertExists()
        }
}
