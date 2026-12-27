package io.github.ankidesk.ui.app

import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.flow.StateFlow
import kotlinx.serialization.Serializable
import io.github.ankidesk.domain.auth.SessionState
import io.github.ankidesk.session.FileTransport
import io.github.ankidesk.session.TransferRoute

internal enum class TransferPhase {
    Queued,
    Indexing,
    Connecting,
    ReceivingOffer,
    Waiting,
    ConfirmTarget,
    Transferring,
    Checking,
    Paused,
    Mobile,
    Interrupted,
    Failed,
    Complete,
    Cancelled,
}

internal enum class TransferAction { Confirm, Pause, Continue, MobileOnce, Cancel, Remove, Extend }

@Serializable
internal data class FileTask(
    val id: String,
    val peer: String,
    val name: String,
    val outgoing: Boolean,
    val sources: List<String> = emptyList(),
    val destination: String = "",
    val paste: Boolean = false,
    val phase: TransferPhase = TransferPhase.Queued,
    val manifest: String = "",
    val entries: Int = 0,
    val total: Long = 0,
    val bytes: Long = 0,
    val index: Int = 0,
    val current: String = "",
    val speed: Long = 0,
    val route: TransferRoute? = null,
    val limit: Long = 0,
    val updated: Long = 0,
    val error: String = "",
    val approved: Boolean = false,
    val targetLabel: String = "",
    val localKey: String = "",
    val trusted: Boolean = false,
    val lastSaved: String = "",
    val connectCode: String = "",
) {
    val finished get() = phase == TransferPhase.Complete || phase == TransferPhase.Cancelled
}

@Serializable
internal data class InboxTrust(val folder: String, val day: Long, val used: Long, val quota: Long = 10L * GIB)

internal const val GIB = 1_073_741_824L
internal const val MIB = 1_048_576L

@Serializable
internal data class TransferBoard(
    val tasks: List<FileTask> = emptyList(),
    val trusted: Map<String, InboxTrust> = emptyMap(),
    val upload: Long = 0,
    val download: Long = 0,
    val alwaysMobile: Boolean = false,
    val lastFolder: String = "",
)

internal interface TransferCenter {
    val board: StateFlow<TransferBoard>

    fun discardDraft(refs: List<String>) {}

    fun queue(peer: String, sources: List<String>, paste: Boolean)

    fun queueByCode(connectCode: String, sources: List<String>) {}

    fun accept(id: String, folder: String, trust: Boolean, quota: Long)

    fun relink(id: String, sources: List<String>)

    fun revoke(peer: String)

    fun act(id: String, action: TransferAction)

    fun limit(id: String?, bytesPerSecond: Long, upload: Boolean)

    fun allowMobile(value: Boolean)

    fun close()
}

internal expect fun createTransferCenter(
    owner: SessionState.SignedIn,
    transport: FileTransport,
    parent: CoroutineScope,
    remoteLatency: () -> Long?,
    defaultDestination: () -> String? = { null },
): TransferCenter?

internal class TransferTools(
    val pickFiles: () -> Unit,
    val pickTree: () -> Unit,
    val chooseDestination: () -> Unit,
    val pasteFiles: () -> Boolean,
    val copyReceived: (String) -> Boolean,
    val reveal: (String) -> Unit,
    val enableNotifications: (() -> Unit)? = null,
)

@Composable
internal expect fun transferTools(onFiles: (List<String>, Boolean) -> Unit, onDestination: (String) -> Unit): TransferTools

@Composable
internal expect fun Modifier.fileDrop(onFiles: (List<String>, Boolean) -> Unit): Modifier
