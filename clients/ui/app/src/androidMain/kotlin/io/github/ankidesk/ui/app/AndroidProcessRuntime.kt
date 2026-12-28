package io.github.ankidesk.ui.app

import io.github.ankidesk.data.AnkiDataContainer

/** Application/FGS lifetime: an Activity can finish while its authorized host keeps serving. */
object AndroidProcessRuntime {
    val graph: AnkiAppGraph by lazy {
        val container =
            AnkiDataContainer(
                database = createPlatformDatabase(),
                sessionStore = createPlatformSessionStore(),
                proxyStore = createPlatformProxyStore(),
            )
        createAnkiAppGraph(container)
    }
}
