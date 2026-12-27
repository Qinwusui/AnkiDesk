// Mobile unit-test host only. Desktop entry points live in native/.
package io.github.ankidesk.ui.app

import androidx.compose.runtime.Composable
import androidx.compose.ui.Modifier
import kotlinx.coroutines.CoroutineScope
import io.github.ankidesk.domain.auth.SessionState
import io.github.ankidesk.session.FileTransport

internal actual fun createTransferCenter(
    owner: SessionState.SignedIn,
    transport: FileTransport,
    parent: CoroutineScope,
    remoteLatency: () -> Long?,
    defaultDestination: () -> String?,
): TransferCenter? = null

@Composable internal actual fun transferTools(onFiles: (List<String>, Boolean) -> Unit, onDestination: (String) -> Unit): TransferTools =
    TransferTools({
    }, {}, {}, { false }, { false }, {})

@Composable internal actual fun Modifier.fileDrop(onFiles: (List<String>, Boolean) -> Unit): Modifier = this
