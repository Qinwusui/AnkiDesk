package io.github.ankidesk.ui.app

import androidx.compose.runtime.Composable
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.Modifier
import kotlinx.coroutines.CoroutineScope
import io.github.ankidesk.domain.auth.SessionState
import io.github.ankidesk.session.FileTransport

internal val LocalTransferNamespace = staticCompositionLocalOf { "" }

internal actual fun createTransferCenter(
    owner: SessionState.SignedIn,
    transport: FileTransport,
    parent: CoroutineScope,
    remoteLatency: () -> Long?,
    defaultDestination: () -> String?,
): TransferCenter? {
    val dir = transferRoot() / transferNamespace(owner)
    return StreamTransfers(transport, AppleStorage(dir), TransferFile(dir), parent, remoteLatency)
}

@Composable
internal actual fun transferTools(onFiles: (List<String>, Boolean) -> Unit, onDestination: (String) -> Unit): TransferTools {
    val namespace = LocalTransferNamespace.current
    return TransferTools(
        pickFiles = { iosMedia.pick(false, namespace) { onFiles(it, false) } },
        pickTree = { iosMedia.pick(true, namespace) { onFiles(it, false) } },
        chooseDestination = { onDestination("Inbox") },
        pasteFiles = { iosMedia.paste(namespace) { onFiles(it, true) } },
        copyReceived = { iosMedia.share(namespace, it, true) },
        reveal = { iosMedia.share(namespace, it, false) },
    )
}

@Composable internal actual fun Modifier.fileDrop(onFiles: (List<String>, Boolean) -> Unit): Modifier = this
