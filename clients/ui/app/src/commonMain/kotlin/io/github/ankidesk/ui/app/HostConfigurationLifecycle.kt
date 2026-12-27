package io.github.ankidesk.ui.app

import io.github.ankidesk.domain.auth.SessionState
import io.github.ankidesk.domain.session.HostAgentController

/** Optional platform persistence. Ready runs only after authorization cleanup and signaling reset. */
interface HostConfigurationLifecycle {
    fun wrap(controller: HostAgentController): HostAgentController = controller

    fun onSessionObserved(state: SessionState)

    suspend fun onAuthorizationReady(state: SessionState.SignedIn)

    suspend fun finish()
}
