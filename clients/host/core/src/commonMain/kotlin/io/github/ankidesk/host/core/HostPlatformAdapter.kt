package io.github.ankidesk.host.core

import io.github.ankidesk.domain.session.PeerCapabilities
import io.github.ankidesk.domain.session.RemoteInputCommand

/** Platform adapter responsible for host screen capture readiness and input injection. */
interface HostPlatformAdapter {
    fun capabilities(): PeerCapabilities

    fun isScreenCaptureReady(): Boolean

    fun isInputReady(): Boolean

    fun prepareHost(): Boolean

    fun stopHost()

    /** Release only inputs accepted from the current remote guest. */
    fun releaseInput() = Unit

    /** Wait for native completion; failure must never be reported as successful input release. */
    suspend fun awaitInputRelease() = releaseInput()

    /** Returns a native pointer result when the platform can report it synchronously. */
    fun injectInputReportingPointer(command: RemoteInputCommand): Boolean? {
        injectInput(command)
        return null
    }

    fun injectInput(command: RemoteInputCommand)
}
