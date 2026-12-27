package io.github.ankidesk.webrtc

import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier

@Composable
expect fun VideoSurface(
    sink: RemoteVideoSink,
    modifier: Modifier = Modifier,
    onVideoSizeChanged: (width: Int, height: Int) -> Unit = { _, _ -> },
)
