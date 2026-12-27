package io.github.ankidesk.ui.app

import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.collectAsState
import kotlinx.coroutines.withContext
import io.github.ankidesk.domain.session.RemoteControlController
import io.github.ankidesk.domain.session.ObserveRemoteSessionUseCase
import io.github.ankidesk.domain.session.SendRemoteInputUseCase
import io.github.ankidesk.domain.session.DisconnectRemoteSessionUseCase
import io.github.ankidesk.feature.session.SessionScreen
import io.github.ankidesk.feature.session.SessionStore
import io.github.ankidesk.ui.designsystem.AnkiTheme
import android.content.pm.ApplicationInfo
import android.os.Bundle
import android.widget.TextView
import io.ktor.client.engine.okhttp.OkHttp
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.launch
import kotlinx.coroutines.withTimeout
import org.json.JSONObject
import io.github.ankidesk.data.AnkiDataContainer
import io.github.ankidesk.data.InMemorySessionStore
import io.github.ankidesk.data.PersistedSession
import io.github.ankidesk.session.FileTransport
import io.github.ankidesk.session.DefaultRemoteSessionManager
import io.github.ankidesk.session.ExchangeContent
import io.github.ankidesk.session.ExchangeKind
import io.github.ankidesk.session.ExchangeResult
import io.github.ankidesk.session.SessionExchange
import kotlinx.coroutines.flow.StateFlow
import io.github.ankidesk.domain.session.PeerCapabilities
import io.github.ankidesk.domain.session.RemoteInputCommand
import io.github.ankidesk.domain.session.RemoteMouseButton
import io.github.ankidesk.domain.session.RemoteSystemAction
import io.github.ankidesk.domain.session.RemoteSessionPhase
import io.github.ankidesk.domain.session.ConnectionPasswordKind
import io.github.ankidesk.host.core.HostPlatformAdapter
import io.github.ankidesk.webrtc.AndroidRemoteVideoSink
import io.github.ankidesk.webrtc.AndroidScreenCaptureBridge
import io.github.ankidesk.webrtc.WebRtcEngine
import io.github.ankidesk.domain.session.IceServerConfig
import org.webrtc.VideoSink
import java.util.concurrent.atomic.AtomicInteger
import io.github.ankidesk.signaling.KtorSignalingService
import io.github.ankidesk.webrtc.AndroidWebRtcEngine
import java.io.File
import java.security.KeyStore
import java.security.cert.CertificateFactory
import java.util.UUID
import javax.net.ssl.SSLContext
import javax.net.ssl.TrustManagerFactory
import javax.net.ssl.X509TrustManager

/** Isolated, opt-in debug APK. No access to real accounts, shared storage or screen capture. */
private object PrivateStorage : TransferStorage by FileTestStorage {
    override fun folderLabel(ref: String): String {
        check(File(ref).name == "inbox")
        return "inbox"
    }

    override suspend fun publish(root: String, parent: String, name: String, stage: File, digest: ByteArray): String {
        check(name == "to-android.bin" && parent == root && stage.canonicalFile.parent == root)
        check(hashFile(stage).contentEquals(digest))
        val target = File(root, name)
        java.nio.file.Files.move(stage.toPath(), target.toPath())
        return target.path
    }
}

class FileInteropActivity : ComponentActivity() {
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.IO)
    private lateinit var root: File
    private lateinit var label: TextView
    private fun status(value: String) {
        root.resolve("status").writeText(value)
        runOnUiThread { label.text = "AnkiDesk file protocol test · $value" }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        check(packageName.endsWith(".interop") && applicationInfo.flags and ApplicationInfo.FLAG_DEBUGGABLE != 0)
        root = filesDir.resolve("native-lab")
        if (!root.resolve("bootstrap").isFile) return finish()
        label = TextView(this)
        setContentView(label)
        AndroidAppContext.init(applicationContext)
        scope.launch {
            try {
                withTimeout(270_000) { exchange() }
                status("complete")
            } catch (e: Exception) {
                val at = e.stackTrace.firstOrNull { it.className.startsWith("io.github.ankidesk") }
                android.util.Log.e("FileInterop", "exchange failed: ${e.javaClass.simpleName}: ${e.message}", e)
                val detail = if (e is IllegalStateException && e.message?.startsWith("Session left ") == true) ":${e.message}" else ""
                status("failed:${e.javaClass.simpleName}:${at?.fileName}:${at?.lineNumber}$detail")
            }
        }
    }

    private suspend fun exchange() {
        val config = root.resolve("bootstrap")
        val data = JSONObject(config.readText())
        check(config.delete())
        // Ephemeral access values are used only on the private fixture APK.
        val connectCode = data.optString("connectCode", "").trim()
        val autoClipboard = data.optBoolean("autoClipboard", false)
        val proof = data.optString("fixtureProof", "")
        val temporary = data.optBoolean("fixtureTemporary")
        if (connectCode.isEmpty()) {
            check(proof.isEmpty() || proof.matches(Regex("[a-f0-9]{32}|[0-9]{8}")))
        } else {
            check(connectCode.matches(Regex("[1-9][0-9]{8}")) && (proof.isEmpty() || proof.length in 6..64))
        }
        val peer = data.optString("peer", "").let { if (it.isEmpty() && connectCode.isNotEmpty()) "" else UUID.fromString(it).toString() }
        val url = data.getString("url")
        check(url.matches(Regex("https://127[.]0[.]0[.]1:[0-9]{4,5}")))
        val email = data.getString("email")
        check(email.endsWith("@example.invalid"))
        val ca = root.resolve("ca.pem").inputStream().use { CertificateFactory.getInstance("X.509").generateCertificate(it) }
        val keys = KeyStore.getInstance(KeyStore.getDefaultType()).apply {
            load(null, null)
            setCertificateEntry("ephemeral", ca)
        }
        val factory = TrustManagerFactory.getInstance(TrustManagerFactory.getDefaultAlgorithm()).apply { init(keys) }
        val trust = factory.trustManagers.single() as X509TrustManager
        val tls = SSLContext.getInstance("TLS").apply { init(null, arrayOf(trust), null) }
        val engine = OkHttp.create { config { sslSocketFactory(tls.socketFactory, trust) } }
        val db = createPlatformDatabase()
        val container = AnkiDataContainer(db, InMemorySessionStore(PersistedSession(serverUrl = url)), engine)
        val signal = KtorSignalingService(container, scope)
        val rtc = AndroidWebRtcEngine(applicationContext)
        try {
            status("login")
            container.authRepository.login(email, data.getString("password"))
            container.deviceRepository.ensureCurrentDeviceRegistered()
            signal.onAccountAuthenticated()
            signal.start()
            signal.connected.first { it }
            if (data.optBoolean("patternHost")) {
                val navigation = data.optBoolean("fixtureNavigation")
                val events = fixtureEvents() + if (navigation) shortcutEvents() else emptyList()
                val source = PatternHost(events, navigation)
                val relay = data.getBoolean("relay")
                val testEngine = object : WebRtcEngine by rtc {
                    override fun createPeerConnection(iceServers: List<IceServerConfig>, forceRelay: Boolean) =
                        rtc.createPeerConnection(iceServers, relay || forceRelay)
                }
                val host = DefaultRemoteSessionManager(signal, testEngine, source, container::currentDeviceId, scope, clipboardEnabled = data.optBoolean("testExchange"))
                check(AndroidScreenCaptureBridge.provider == null)
                AndroidScreenCaptureBridge.provider = source
                try {
                    host.restoreHostAccessPolicy(proof, proof.isNotEmpty() || temporary)
                    host.setHostingEnabled(true)
                    withTimeout(5_000) { host.hostStatus.first { it.hostingEnabled && it.screenCaptureReady && it.inputReady } }
                    if (temporary) {
                        val code = requireNotNull(host.hostStatus.value.temporaryPassword).value
                        check(code.matches(Regex("[0-9]{8}")))
                        root.resolve("one-use").writeText(code)
                    }
                    status("ready")
                    withTimeout(90_000) { host.hostStatus.first { it.activeSessionId != null } }
                    status("connected")
                    withTimeout(70_000) {
                        while (!source.valid.get()) {
                            check(!source.invalid.get())
                            status("pattern:${source.frames.get()}")
                            delay(200)
                        }
                    }
                    if (data.optBoolean("testExchange")) checkClipboard(host.hostExchange)
                    root.resolve("input-count").writeText(events.size.toString())
                    status("inputs")
                    withTimeout(140_000) { host.hostStatus.first { it.activeSessionId == null } }
                    check(!source.invalid.get() && source.frames.get() >= 15)
                } finally {
                    host.stopHostingAndClearPassword()
                    AndroidScreenCaptureBridge.provider = null
                }
                return
            }
            if (data.optBoolean("mediaStoreReceive")) {
                val files = FileTransport(signal, rtc, container::currentDeviceId)
                val expectedCount = data.optInt("mediaStoreCount", 2)
                val queue =
                    StreamTransfers(
                        transport = files,
                        store = AndroidTransferStorage(applicationContext, root.resolve("ms-stage").apply { mkdirs() }),
                        directory = root.resolve("ms-journal").apply { mkdirs() },
                        parent = scope,
                        remoteLatency = { null },
                        defaultAutoReceiveDestination = { MEDIASTORE_DOWNLOADS_ROOT },
                    )
                try {
                    status("ready")
                    withTimeout(90_000) {
                        queue.board.first { b -> b.tasks.count { !it.outgoing && it.phase == TransferPhase.Complete } >= expectedCount }
                    }
                    val done = queue.board.value.tasks.filter { !it.outgoing && it.phase == TransferPhase.Complete }
                    check(done.size >= expectedCount && done.all { it.approved && !it.trusted && it.destination == MEDIASTORE_DOWNLOADS_ROOT })
                    status("mediastore-complete")
                    delay(1_500)
                } finally {
                    queue.close()
                }
                return
            }
            if (data.optBoolean("patternSession")) {
                val controller =
                    DefaultRemoteSessionManager(
                        signal,
                        rtc,
                        NoHost,
                        container::currentDeviceId,
                        scope,
                        clipboardEnabled = data.optBoolean("testExchange") || autoClipboard,
                        clipboardAutoSync = { autoClipboard },
                    )
                status("ready")
                withTimeout(75_000) { while (!root.resolve("begin").exists()) delay(100) }
                try {
                    val displays = data.optInt("displayCount", 1)
                    viewTestPattern(
                        controller,
                        peer,
                        data.getBoolean("relay"),
                        data.optBoolean("testExchange"),
                        proof,
                        temporary,
                        displays,
                        connectCode,
                        autoClipboard,
                    )
                } finally {
                    controller.disconnect("fixture complete")
                }
                return
            }
            val pasteFixture = data.optBoolean("pasteFixture")
            val files = FileTransport(signal, rtc, container::currentDeviceId)
            status("ready")
            val invitation = files.invites.first { it.controllerDeviceId == peer && it.transferRoute in 1..2 }
            status("negotiating")
            files.receive(invitation) { wire ->
                status("authenticated")
                val offer = wire.readOffer()
                check(offer.summary == "to-android.bin" && offer.entries == 1 && offer.size == 1048587L && offer.paste == pasteFixture)
                val folder = root.resolve("inbox").apply { check(mkdir()) }
                val task = FileTask(offer.id, peer, offer.summary, false, destination = folder.canonicalPath,
                    manifest = offer.hash, entries = 1, total = offer.size, paste = pasteFixture, approved = true, localKey = "ab12")
                Receipt(root.resolve("receipt")).use { receipt ->
                    FileStream(wire, PrivateStorage, { 0L }) { _, _, _, _ -> }.receive(task, receipt) { }
                }
            }
            val received = root.resolve("inbox/to-android.bin")
            check(hashFile(received).hex() == data.getString("expected"))
            status("received")
            // Optional second transfer keeps the same ephemeral signed Android device.
            // Only fixed files in the isolated test APK's private storage are eligible.
            val resumeFixture = data.optBoolean("resumeFixture")
            if (resumeFixture) check(data.optBoolean("inboxFixture") && !pasteFixture)
            val uploads = if (data.optBoolean("inboxFixture") && !resumeFixture) {
                listOf("from-android.bin", "next-android.bin")
            } else {
                listOf("from-android.bin")
            }
            for ((index, name) in uploads.withIndex()) {
                delay(1800)
                val upload = root.resolve(name)
                check(upload.isFile && upload.length() == 1048587L)
                val manifest = indexSources(FileTestStorage, listOf(upload.canonicalPath))
                val task = FileTask(UUID.randomUUID().toString(), peer, upload.name, true, manifest = manifest.hash,
                    entries = 1, total = upload.length(), paste = pasteFixture, approved = !pasteFixture)
                files.send(peer, { route -> status("sending:${route.name}") }) { wire ->
                    FileStream(wire, PrivateStorage, { 0L }) { _, _, _, _ -> }.send(task, manifest) { label ->
                        check(pasteFixture && label == "inbox")
                        root.resolve(if (index == 0) "paste-approved" else "next-approved").writeText("ok")
                    }
                }
            }
            if (resumeFixture) {
                delay(1800)
                runResumeFixture(files, peer, root, PrivateStorage, data.optBoolean("revokeResume"), ::status)
            }
            delay(1000)
        } finally {
            signal.stop()
            rtc.dispose()
            container.close()
            db.close()
        }
    }

    // This debug controller cannot access a system input sink or capture a display.
    private object NoHost : HostPlatformAdapter {
        override fun capabilities() = PeerCapabilities()
        override fun isScreenCaptureReady() = false
        override fun isInputReady() = false
        override fun prepareHost() = false
        override fun stopHost() = Unit
        override fun injectInput(command: RemoteInputCommand) = error("no input injection in fixture")
    }

    private fun fixtureEvents() = listOf(
                RemoteInputCommand.MovePointer(0f, .5f),
                RemoteInputCommand.MouseButton(RemoteMouseButton.Left, true, .5f, .75f),
                RemoteInputCommand.MovePointer(.25f, .5f),
                RemoteInputCommand.MouseButton(RemoteMouseButton.Left, false, .25f, .5f),
                RemoteInputCommand.MouseButton(RemoteMouseButton.Right, true, 0f, 1f),
                RemoteInputCommand.MouseButton(RemoteMouseButton.Right, false, 0f, 1f),
                RemoteInputCommand.MouseWheel(-1.5f, 3f, .25f, .5f),
                RemoteInputCommand.Key(0xe3, true), RemoteInputCommand.Key(6, true),
                RemoteInputCommand.Key(6, false), RemoteInputCommand.Key(0xe3, false),
                RemoteInputCommand.Text("中文🙂"),
            )

    // Test-only contract. The host compares commands in memory and never calls
    // accessibility APIs. Do not derive expected actions from received bytes.
    private fun shortcutEvents(): List<RemoteInputCommand> = buildList {
        for (action in listOf(RemoteSystemAction.Back, RemoteSystemAction.Home, RemoteSystemAction.Recents)) {
            add(RemoteInputCommand.SystemAction(action))
        }
        for (usage in listOf(4, 6, 27, 25, 29)) {
            add(RemoteInputCommand.Key(0xe0, true))
            add(RemoteInputCommand.Key(usage, true))
            add(RemoteInputCommand.Key(usage, false))
            add(RemoteInputCommand.Key(0xe0, false))
        }
        for (usage in listOf(40, 43, 41, 42)) {
            add(RemoteInputCommand.Key(usage, true))
            add(RemoteInputCommand.Key(usage, false))
        }
    }

    private suspend fun checkClipboard(exchange: StateFlow<SessionExchange?>, autoClipboard: Boolean = false) = withTimeout(65_000) {
        // Never access ClipboardManager. The native lab publishes a single fixed UTF-8 value.
        val wire = checkNotNull(exchange.first { it != null })
        val data = "AnkiDesk · 仅测试 / 🙂\n".encodeToByteArray()
        if (autoClipboard) {
            check(wire.pending.value == null)
            val content = checkNotNull(wire.received.first { it != null })
            check(wire.pending.value == null && content.bytes.contentEquals(data) && wire.consume(content))
            check(wire.send(ExchangeContent(ExchangeKind.Text, data)) == ExchangeResult.Delivered)
        } else {
            val offer = checkNotNull(wire.pending.first { it != null })
            check(offer.kind == ExchangeKind.Text && offer.bytes == data.size)
            check(wire.respond(offer, true))
            val content = checkNotNull(wire.received.first { it != null })
            check(content.bytes.contentEquals(data) && wire.consume(content))
            check(wire.send(ExchangeContent(ExchangeKind.Text, data)) == ExchangeResult.Delivered)
        }
    }

    private suspend fun viewTestPattern(
        controller: DefaultRemoteSessionManager,
        peer: String,
        relay: Boolean,
        testExchange: Boolean,
        proof: String,
        temporary: Boolean,
        displays: Int,
        connectCode: String = "",
        autoClipboard: Boolean = false,
    ) {
        status("requesting")
        if (connectCode.isNotEmpty()) {
            controller.connectByCode(
                connectCode = connectCode,
                password = proof,
                forceRelay = relay,
                passwordKind = ConnectionPasswordKind.Permanent,
                onPasswordResult = null,
            )
        } else {
            controller.connectDisplays(
                peer, "Synthetic lab source", proof, relay,
                if (temporary) ConnectionPasswordKind.Temporary else ConnectionPasswordKind.Permanent,
                onPasswordResult = null, displays = displays,
            )
        }
        withTimeout(52_000) {
            var phase = ""
            while (true) {
                val state = controller.sessionState.value
                if (state.phase.name != phase) {
                    phase = state.phase.name
                    status("view:$phase")
                }
                if (state.phase == RemoteSessionPhase.Active) break
                check(state.phase != RemoteSessionPhase.Failed && state.phase != RemoteSessionPhase.Reconnecting) {
                    "Session left connecting: ${state.phase} ${state.errorMessage.orEmpty()}"
                }
                delay(80)
            }
        }
        val state = controller.sessionState.value
        check((if (connectCode.isNotEmpty()) state.peerDeviceId?.isNotBlank() == true else state.peerDeviceId == peer) && state.capabilities.screenCapture)
        check(state.capabilities.pointerInput && state.capabilities.keyboardInput && state.capabilities.textInput)
        check(!state.capabilities.systemActions && !state.capabilities.touchInput)
        status("granted")
        if (displays > 1) {
            verifyDisplays(controller, displays, testExchange)
            return
        }
        val sink = withTimeout(18_000) { controller.remoteVideoSink.first { it != null } } as AndroidRemoteVideoSink
        val changes = AtomicInteger(0)
        val previous = AtomicInteger(-1)
        val marker = VideoSink { frame ->
            if (frame.rotatedWidth != 1920 || frame.rotatedHeight != 1080) return@VideoSink
            val yuv = frame.buffer.toI420() ?: return@VideoSink
            try {
                val y = yuv.dataY.get(yuv.strideY * 32 + 32).toInt() and 255
                if (kotlin.math.abs(previous.getAndSet(y) - y) > 6) changes.incrementAndGet()
            } finally { yuv.release() }
        }
        sink.track.addSink(marker)
        try {
            withTimeout(55_000) {
                while (changes.get() < 10) {
                    val current = controller.sessionState.value
                    check(current.phase == RemoteSessionPhase.Active) {
                        "Session left Active during preparing: ${current.phase} ${current.errorMessage.orEmpty()}"
                    }
                    status("preparing:${changes.get()}")
                    delay(500)
                }
            }
            // The dedicated harness passes only the device id of a verified pattern-only Host.
            // No user-provided commands, credentials, keystrokes or clipboard data are read.
            val events = fixtureEvents()
            for (event in events) { controller.sendInput(event); delay(40) }
            withTimeout(75_000) {
                while (changes.get() < 30) {
                    val current = controller.sessionState.value
                    check(current.phase == RemoteSessionPhase.Active) {
                        "Session left Active during receiving: ${current.phase} ${current.errorMessage.orEmpty()}"
                    }
                    status("receiving:${changes.get()}")
                    delay(500)
                }
            }
            check(controller.sessionState.value.phase == RemoteSessionPhase.Active)
            if (testExchange || autoClipboard) checkClipboard(controller.controllerExchange, autoClipboard)
            status("decoded:${changes.get()}")
            withTimeout(60_000) { while (!root.resolve("end").exists()) delay(100) }
        } finally { sink.track.removeSink(marker) }
    }

    private suspend fun showTestSession(controller: DefaultRemoteSessionManager) = withContext(Dispatchers.Main) {
        // Only the synthetic commands below reach the pattern checker. The
        // production toolbar uses its real selection path, not a scripted model.
        val readOnly = object : RemoteControlController by controller {
            override fun sendInput(command: RemoteInputCommand) = Unit
        }
        val store = SessionStore(
            ObserveRemoteSessionUseCase(readOnly), SendRemoteInputUseCase(readOnly), DisconnectRemoteSessionUseCase(readOnly),
            scope = scope, selectDisplay = controller::selectDisplay,
        )
        setContent {
            DisposableEffect(store) { onDispose { store.close() } }
            AnkiTheme { SessionScreen(store, controller.remoteVideoSink.collectAsState().value, isZh = true) }
        }
    }

    private suspend fun verifyDisplays(controller: DefaultRemoteSessionManager, count: Int, testExchange: Boolean) {
        val initial = controller.sessionState.value
        val sid = checkNotNull(initial.sessionId)
        check(initial.displayCount == count)
        val useToolbar = root.resolve("toolbar").isFile
        if (useToolbar) showTestSession(controller)
        val history = mutableMapOf<Int, AndroidRemoteVideoSink>()
        val route = (0 until count).toList() + 0
        for ((serial, slot) in route.withIndex()) {
            status("select:$serial:$slot")
            if (serial > 0) {
                controller.selectDisplay("not-this-session", slot)
                check(!controller.sessionState.value.switchingDisplay)
                if (!useToolbar) {
                    controller.selectDisplay(sid, slot)
                    if (controller.sessionState.value.switchingDisplay) controller.sendInput(RemoteInputCommand.Text("stale"))
                }
            }
            withTimeout(if (useToolbar) 40_000L else 22_000L) {
                controller.sessionState.first {
                    check(it.phase == RemoteSessionPhase.Active && it.sessionId == sid)
                    !it.switchingDisplay && it.selectedDisplay == slot
                }
            }
            val sink = controller.remoteVideoSink.value as AndroidRemoteVideoSink
            check(history[slot]?.let { it === sink } != false && history.none { it.key != slot && it.value === sink })
            history[slot] = sink
            val changed = AtomicInteger(0)
            val wrong = AtomicInteger(0)
            val last = AtomicInteger(-1)
            val marker = VideoSink { frame ->
                if (frame.rotatedWidth != 1920 || frame.rotatedHeight != 1080) { wrong.incrementAndGet(); return@VideoSink }
                val image = frame.buffer.toI420() ?: return@VideoSink
                try {
                    val offset = 32 * image.strideY
                    val id = image.dataY.get(offset + 592).toInt() and 255
                    if (kotlin.math.abs(id - (40 + slot * 72)) > 20) wrong.incrementAndGet()
                    val sample = image.dataY.get(offset + 32).toInt() and 255
                    if (kotlin.math.abs(last.getAndSet(sample) - sample) > 6) changed.incrementAndGet()
                } finally { image.release() }
            }
            sink.track.addSink(marker)
            try {
                status("frames:$serial:$slot")
                withTimeout(22_000) { while (changed.get() < 15) { check(wrong.get() == 0); delay(100) } }
                if (serial == 0) {
                    for (event in fixtureEvents()) { controller.sendInput(event); delay(40) }
                    if (testExchange) checkClipboard(controller.controllerExchange)
                } else {
                    controller.sendInput(RemoteInputCommand.Text("screen-check"))
                }
                delay(450)
                val stopped = history.filterKeys { it != slot }.mapValues { it.value.frameCount.get() }
                val before = changed.get()
                withTimeout(15_000) { while (changed.get() < before + 15) delay(100) }
                check(stopped.all { (i, n) -> history.getValue(i).frameCount.get() == n })
                check(wrong.get() == 0 && controller.sessionState.value.sessionId == sid)
                val codec = controller.sessionState.value.negotiatedCodec.uppercase()
                check(codec in setOf("VP8", "H264", "H.264"))
                root.resolve("slot-$serial").writeText("$slot:${changed.get()}:$codec")
            } finally { sink.track.removeSink(marker) }
        }
        status("decoded:displays")
        withTimeout(60_000) { while (!root.resolve("end").exists()) delay(100) }
    }

    override fun onDestroy() {
        scope.cancel()
        super.onDestroy()
    }
}
