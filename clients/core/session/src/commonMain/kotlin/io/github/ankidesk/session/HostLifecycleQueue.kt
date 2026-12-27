package io.github.ankidesk.session

import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CompletableDeferred
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.CoroutineStart
import kotlinx.coroutines.Job
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.launch

/** Serializes host settings and native lifecycle effects without blocking UI setter calls. */
@Suppress("TooGenericExceptionCaught") // A native adapter failure must not terminate the command queue or strand callers.
internal class HostLifecycleQueue(private val scope: CoroutineScope, onFailure: (Exception) -> Unit) {
    private val commands = Channel<suspend () -> Unit>(Channel.UNLIMITED)

    init {
        scope.launch(start = CoroutineStart.UNDISPATCHED) {
            try {
                for (command in commands) {
                    try {
                        command()
                    } catch (e: CancellationException) {
                        throw e
                    } catch (e: Exception) {
                        onFailure(e)
                    }
                }
            } finally {
                commands.cancel()
            }
        }
    }

    fun submit(action: suspend () -> Unit) {
        commands.trySend(action)
    }

    suspend fun <T> call(action: suspend () -> T): T {
        val result = CompletableDeferred<T>()
        val completion = scope.coroutineContext[Job]?.invokeOnCompletion { result.cancel() }
        return try {
            commands.send {
                try {
                    result.complete(action())
                } catch (e: Exception) {
                    result.completeExceptionally(e)
                    throw e
                }
            }
            result.await()
        } finally {
            completion?.dispose()
        }
    }
}
