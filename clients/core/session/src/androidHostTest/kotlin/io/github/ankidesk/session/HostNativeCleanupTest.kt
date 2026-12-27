package io.github.ankidesk.session

import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.launch
import kotlinx.coroutines.test.runCurrent
import kotlinx.coroutines.test.runTest
import io.github.ankidesk.domain.session.IceServerConfig
import io.github.ankidesk.domain.session.PeerCapabilities
import io.github.ankidesk.domain.session.RemoteInputCommand
import io.github.ankidesk.domain.session.RemoteSessionPhase
import io.github.ankidesk.host.core.HostPlatformAdapter
import io.github.ankidesk.webrtc.AnkiPeerConnection
import io.github.ankidesk.webrtc.LocalVideoTrackHandle
import io.github.ankidesk.webrtc.PeerConnectionStatus
import io.github.ankidesk.webrtc.WebRtcEngine
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFalse
import kotlin.test.assertNotNull
import kotlin.test.assertNull
import kotlin.test.assertTrue

@OptIn(ExperimentalCoroutinesApi::class)
class HostNativeCleanupTest {
    @Test
    fun missingNativeCompletionStillClosesOwnedResourcesAndStopsHost() =
        runTest {
            val bus = FakeSignalingBus()
            val mesh = FakeWebRtcPair()
            val adapter = CleanupHostAdapter()
            val host = DefaultRemoteSessionManager(bus.forHost(), mesh.engine(true), adapter, { "host-1" }, backgroundScope)
            val ctrl =
                DefaultRemoteSessionManager(bus.forController(), mesh.engine(false), RecordingHostAdapter(), { "ctrl-1" }, backgroundScope)
            host.setAccessPassword("secret99")
            host.setHostingEnabled(true)
            ctrl.connect("host-1", "Host", "secret99", false)
            runCurrent()
            assertNotNull(host.hostStatus.value.activeSessionId)
            val oldPeer = mesh.hostPc!!
            adapter.nativeFailure = true
            host.setHostingEnabled(false)
            runCurrent()
            assertNull(host.hostStatus.value.activeSessionId)
            assertFalse(host.hostStatus.value.hostingEnabled)
            assertEquals(1, adapter.stops)
            assertTrue(oldPeer.closeCount > 0, "Native release failure must still close its owned peer")
            assertTrue(
                host.hostStatus.value.statusDetail
                    .contains("completion unavailable"),
            )
            adapter.nativeFailure = false
            host.setHostingEnabled(true)
            runCurrent()
            assertTrue(host.hostStatus.value.hostingEnabled, "Failed native release must not deadlock the lifecycle command queue")
        }

    @Test
    fun nativeCompletionIsAwaitedBeforeCleanupAcknowledgementAndReplacementGuest() =
        runTest {
            val bus = FakeSignalingBus()
            val mesh = FakeWebRtcPair()
            val adapter = CleanupHostAdapter()
            val host = DefaultRemoteSessionManager(bus.forHost(), mesh.engine(true), adapter, { "host-1" }, backgroundScope)
            val ctrl =
                DefaultRemoteSessionManager(bus.forController(), mesh.engine(false), RecordingHostAdapter(), { "ctrl-1" }, backgroundScope)
            host.setAccessPassword("secret99")
            host.setHostingEnabled(true)
            ctrl.connect("host-1", "Host", "secret99", false)
            runCurrent()
            val oldSession = host.hostStatus.value.activeSessionId
            assertNotNull(oldSession)
            val oldPeer = mesh.hostPc!!
            adapter.nativeCompletion = CompletableDeferred()
            var acknowledged = false
            backgroundScope.launch {
                host.disconnectActiveGuest()
                acknowledged = true
            }
            runCurrent()
            assertFalse(acknowledged)
            assertEquals(oldSession, host.hostStatus.value.activeSessionId, "Do not publish completed native cleanup early")
            ctrl.connect("host-1", "Host", "secret99", false)
            runCurrent()
            assertFalse(acknowledged)
            adapter.nativeCompletion!!.complete(Unit)
            runCurrent()
            assertTrue(acknowledged)
            assertNotNull(host.hostStatus.value.activeSessionId)
            assertTrue(oldSession != host.hostStatus.value.activeSessionId)
            assertTrue(oldPeer.closeCount > 0)
            assertEquals(RemoteSessionPhase.Active, ctrl.sessionState.value.phase)
        }

    @Test
    fun disconnectReleasesAcceptedNativeInputExactlyOnce() =
        runTest {
            val bus = FakeSignalingBus()
            val mesh = FakeWebRtcPair()
            val adapter = CleanupHostAdapter()
            val host = DefaultRemoteSessionManager(bus.forHost(), mesh.engine(true), adapter, { "host-1" }, backgroundScope)
            val ctrl =
                DefaultRemoteSessionManager(bus.forController(), mesh.engine(false), RecordingHostAdapter(), { "ctrl-1" }, backgroundScope)
            host.setAccessPassword("secret99")
            host.setHostingEnabled(true)
            ctrl.connect("host-1", "Host", "secret99", false)
            runCurrent()
            ctrl.sendInput(RemoteInputCommand.Key(4, true))
            runCurrent()
            ctrl.disconnect()
            runCurrent()
            assertEquals(listOf("input", "release"), adapter.operations)
            host.disconnectActiveGuest()
            runCurrent()
            assertEquals(1, adapter.operations.count { it == "release" })
        }

    @Test
    fun failedHostTransportReleasesInputWithoutWaitingForSignalingEnd() =
        runTest {
            val bus = FakeSignalingBus()
            val mesh = FakeWebRtcPair()
            val adapter = CleanupHostAdapter()
            val host = DefaultRemoteSessionManager(bus.forHost(), mesh.engine(true), adapter, { "host-1" }, backgroundScope)
            val ctrl =
                DefaultRemoteSessionManager(bus.forController(), mesh.engine(false), RecordingHostAdapter(), { "ctrl-1" }, backgroundScope)
            host.setAccessPassword("secret99")
            host.setHostingEnabled(true)
            ctrl.connect("host-1", "Host", "secret99", false)
            runCurrent()
            ctrl.sendInput(RemoteInputCommand.Key(4, true))
            runCurrent()
            val oldPeer = mesh.hostPc!!
            oldPeer.emitStatus(PeerConnectionStatus.Failed)
            runCurrent()
            assertNull(host.hostStatus.value.activeSessionId)
            assertEquals(listOf("input", "release"), adapter.operations)
            ctrl.connect("host-1", "Host", "secret99", false)
            runCurrent()
            val replacement = host.hostStatus.value.activeSessionId
            assertNotNull(replacement, "Replacement guest must actually be established before stale cleanup is tested")
            oldPeer.emitStatus(PeerConnectionStatus.Closed)
            runCurrent()
            assertEquals(replacement, host.hostStatus.value.activeSessionId)
            assertEquals(1, adapter.operations.count { it == "release" })
        }

    @Test
    fun unavailableCaptureNeverProducesAnAuthenticatedMediaOffer() =
        runTest {
            val bus = FakeSignalingBus()
            val mesh = FakeWebRtcPair()
            val adapter = CleanupHostAdapter()
            var offers = 0
            val delegate = mesh.engine(true)
            val engine =
                object : WebRtcEngine {
                    override fun createPeerConnection(iceServers: List<IceServerConfig>, forceRelay: Boolean): AnkiPeerConnection {
                        val peer = delegate.createPeerConnection(iceServers, forceRelay)
                        return object : AnkiPeerConnection by peer {
                            override fun attachScreenVideoTrack(fps: Int): LocalVideoTrackHandle? = null

                            override suspend fun createOffer(): String {
                                offers++
                                return peer.createOffer()
                            }
                        }
                    }
                }
            val host = DefaultRemoteSessionManager(bus.forHost(), engine, adapter, { "host-1" }, backgroundScope)
            val ctrl =
                DefaultRemoteSessionManager(bus.forController(), mesh.engine(false), RecordingHostAdapter(), { "ctrl-1" }, backgroundScope)
            host.setAccessPassword("secret99")
            host.setHostingEnabled(true)
            ctrl.connect("host-1", "Host", "secret99", false)
            runCurrent()
            assertEquals(0, offers, "A null capture track must fail before in-band media SDP is offered")
            assertNull(host.hostStatus.value.activeSessionId)
            assertEquals(listOf("release"), adapter.operations)
        }

    @Test
    fun captureLossEndsOwnedGuestAndRejectsFurtherInput() =
        runTest {
            val bus = FakeSignalingBus()
            val mesh = FakeWebRtcPair()
            val adapter = CleanupHostAdapter()
            val host = DefaultRemoteSessionManager(bus.forHost(), mesh.engine(true), adapter, { "host-1" }, backgroundScope)
            val ctrl =
                DefaultRemoteSessionManager(bus.forController(), mesh.engine(false), RecordingHostAdapter(), { "ctrl-1" }, backgroundScope)
            host.setAccessPassword("secret99")
            host.setHostingEnabled(true)
            ctrl.connect("host-1", "Host", "secret99", false)
            runCurrent()
            adapter.ready = false
            host.refreshHostReadiness()
            runCurrent()
            ctrl.sendInput(RemoteInputCommand.Key(4, true))
            runCurrent()
            assertNull(host.hostStatus.value.activeSessionId)
            assertEquals(listOf("release"), adapter.operations)
        }

    @Test
    fun missingRequiredPermissionsDeclineBeforeCreatingNativePeer() =
        runTest {
            listOf(false to true, true to false).forEach { (capture, input) ->
                val bus = FakeSignalingBus()
                val mesh = FakeWebRtcPair()
                val adapter =
                    CleanupHostAdapter().apply {
                        ready = capture
                        inputReady = input
                    }
                val host = DefaultRemoteSessionManager(bus.forHost(), mesh.engine(true), adapter, { "host-1" }, backgroundScope)
                val ctrl =
                    DefaultRemoteSessionManager(
                        bus.forController(),
                        mesh.engine(false),
                        RecordingHostAdapter(),
                        { "ctrl-1" },
                        backgroundScope,
                    )
                host.setAccessPassword("secret99")
                host.setHostingEnabled(true)
                ctrl.connect("host-1", "Host", "secret99", false)
                runCurrent()
                assertNull(host.hostStatus.value.activeSessionId)
                assertNull(mesh.hostPc, "Denied permissions must not create a native peer or capture pipeline")
                assertTrue(adapter.operations.isEmpty())
            }
        }

    @Test
    fun normalRecheckRetriesPendingReleaseAfterPermissionReturns() =
        runTest {
            val bus = FakeSignalingBus()
            val mesh = FakeWebRtcPair()
            val adapter = CleanupHostAdapter()
            val host = DefaultRemoteSessionManager(bus.forHost(), mesh.engine(true), adapter, { "host-1" }, backgroundScope)
            adapter.pendingRelease = true
            host.refreshHostReadiness()
            runCurrent()
            assertTrue(host.hostStatus.value.inputReady)
            assertFalse(adapter.pendingRelease)
            assertEquals(listOf("release"), adapter.operations)
        }

    @Test
    fun inputPermissionLossEndsOwnedGuestWithoutFakingCaptureLoss() =
        runTest {
            val bus = FakeSignalingBus()
            val mesh = FakeWebRtcPair()
            val adapter = CleanupHostAdapter()
            val host = DefaultRemoteSessionManager(bus.forHost(), mesh.engine(true), adapter, { "host-1" }, backgroundScope)
            val ctrl =
                DefaultRemoteSessionManager(bus.forController(), mesh.engine(false), RecordingHostAdapter(), { "ctrl-1" }, backgroundScope)
            host.setAccessPassword("secret99")
            host.setHostingEnabled(true)
            ctrl.connect("host-1", "Host", "secret99", false)
            runCurrent()
            adapter.inputReady = false
            assertTrue(host.hostStatus.value.screenCaptureReady)
            host.refreshHostReadiness()
            runCurrent()
            ctrl.sendInput(RemoteInputCommand.Key(4, true))
            runCurrent()
            assertNull(host.hostStatus.value.activeSessionId)
            assertEquals(listOf("release"), adapter.operations)
            assertTrue(host.hostStatus.value.screenCaptureReady)
            assertFalse(host.hostStatus.value.inputReady)
        }
}

private class CleanupHostAdapter : HostPlatformAdapter {
    var ready = true
    var inputReady = true
    var pendingRelease = false
    var nativeFailure = false
    var stops = 0
    var nativeCompletion: CompletableDeferred<Unit>? = null
    val operations = mutableListOf<String>()

    override fun capabilities() = PeerCapabilities(screenCapture = ready)

    override fun isScreenCaptureReady() = ready

    override fun isInputReady() = inputReady && !pendingRelease

    override fun prepareHost() = ready

    override fun stopHost() {
        stops++
    }

    override fun injectInput(command: RemoteInputCommand) {
        operations += "input"
    }

    override suspend fun awaitInputRelease() {
        nativeCompletion?.await()
        check(!nativeFailure) { "Native input completion unavailable" }
        releaseInput()
    }

    override fun releaseInput() {
        pendingRelease = false
        operations += "release"
    }
}
