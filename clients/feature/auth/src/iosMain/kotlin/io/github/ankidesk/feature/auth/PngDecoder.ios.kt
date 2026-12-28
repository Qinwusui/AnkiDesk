package io.github.ankidesk.feature.auth

import androidx.compose.ui.graphics.ImageBitmap
import androidx.compose.ui.graphics.toComposeImageBitmap
import org.jetbrains.skia.Image
import kotlin.io.encoding.Base64
import kotlin.io.encoding.ExperimentalEncodingApi

@OptIn(ExperimentalEncodingApi::class)
internal actual fun decodePngImageBitmap(base64: String): ImageBitmap? =
    runCatching {
        val bytes = Base64.decode(base64)
        Image.makeFromEncoded(bytes).toComposeImageBitmap()
    }.getOrNull()
