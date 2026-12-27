// JVM is a host for shared mobile tests only, not a video client.
package io.github.ankidesk.webrtc

import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier

@Composable
actual fun VideoSurface(sink: RemoteVideoSink, modifier: Modifier, onVideoSizeChanged: (width: Int, height: Int) -> Unit) = Unit
