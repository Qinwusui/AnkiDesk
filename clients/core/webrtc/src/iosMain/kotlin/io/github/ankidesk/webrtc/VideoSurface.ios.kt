package io.github.ankidesk.webrtc

import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.ui.Modifier
import androidx.compose.ui.viewinterop.UIKitInteropProperties
import androidx.compose.ui.viewinterop.UIKitView
import platform.UIKit.UIView

interface IosVideoSink : RemoteVideoSink {
    fun makeView(onSize: (Int, Int) -> Unit): UIView
    fun detach(view: UIView)
}

@Composable
actual fun VideoSurface(sink: RemoteVideoSink, modifier: Modifier, onVideoSizeChanged: (width: Int, height: Int) -> Unit) {
    val video = sink as IosVideoSink
    val resize by rememberUpdatedState(onVideoSizeChanged)
    val view = remember(video) { video.makeView { w, h -> resize(w, h) } }
    DisposableEffect(view) { onDispose { video.detach(view) } }
    UIKitView(factory = { view }, modifier = modifier, properties = UIKitInteropProperties(interactionMode = null))
}
