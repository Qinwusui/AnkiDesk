package io.github.ankidesk.ui.app

internal suspend fun shutdownOwnedSessions(disconnect: suspend () -> Unit, stopHost: suspend () -> Unit, close: () -> Unit) {
    try {
        disconnect()
    } finally {
        try {
            stopHost()
        } finally {
            close()
        }
    }
}
