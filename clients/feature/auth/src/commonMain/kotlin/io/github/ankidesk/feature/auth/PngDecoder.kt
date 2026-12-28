package io.github.ankidesk.feature.auth

import androidx.compose.ui.graphics.ImageBitmap

internal expect fun decodePngImageBitmap(base64: String): ImageBitmap?
