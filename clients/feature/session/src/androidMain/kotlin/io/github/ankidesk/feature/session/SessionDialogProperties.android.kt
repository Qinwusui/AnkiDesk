package io.github.ankidesk.feature.session

import androidx.compose.ui.window.DialogProperties

internal actual fun sessionDialogProperties(): DialogProperties =
    DialogProperties(usePlatformDefaultWidth = false, decorFitsSystemWindows = false)
