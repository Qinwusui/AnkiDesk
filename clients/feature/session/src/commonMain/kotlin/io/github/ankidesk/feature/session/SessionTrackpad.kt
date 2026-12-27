package io.github.ankidesk.feature.session

import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.testTag

/** Full-screen transparent virtual pointer layer; never obscures the remote screen. */
@Composable
internal fun SessionTrackpad(
    state: SessionUiState,
    strings: SessionStrings,
    onIntent: (SessionIntent) -> Unit,
    modifier: Modifier = Modifier,
    geometry: (() -> ViewportGeometry)? = null,
) {
    val latestState by rememberUpdatedState(state)
    val onPadIntent = trackpadIntentHandler(state.videoGeometryRevision, onIntent)
    val gestureModifier =
        if (geometry != null) {
            Modifier.fullScreenPointerInput(
                key = state.remote.sessionId to state.videoGeometryRevision,
                geometry = geometry,
                state = { latestState },
                onIntent = onIntent,
            )
        } else {
            Modifier.trackpadInput(state.remote.sessionId to state.videoGeometryRevision, onPadIntent)
        }
    Box(
        modifier
            .fillMaxSize()
            .testTag("session-trackpad-surface")
            .then(gestureModifier),
    )
}

private fun trackpadIntentHandler(geometryRevision: Int, onIntent: (SessionIntent) -> Unit): (SessionIntent) -> Unit =
    { intent ->
        if (intent is SessionIntent.TrackpadAction) {
            onIntent(SessionIntent.TrackpadInput(intent, geometryRevision))
        } else {
            onIntent(intent)
        }
    }
