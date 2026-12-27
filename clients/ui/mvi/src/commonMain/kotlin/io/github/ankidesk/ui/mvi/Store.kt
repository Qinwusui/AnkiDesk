package io.github.ankidesk.ui.mvi

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.channels.Channel
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.receiveAsFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch

/**
 * Holds the state of one screen and is the only thing allowed to change it.
 *
 * The UI sends [Intent]s with [dispatch] and renders [state]. Intents are handled one at a
 * time, in the order they were dispatched. One-off events that are not state, such as
 * navigation or a transient message, are delivered once through [effects].
 *
 * The store works for as long as [scope] is active. Intents dispatched afterwards are ignored.
 */
abstract class Store<State : Any, Intent : Any, Effect : Any>(initialState: State, scope: CoroutineScope) {
    private val mutableState = MutableStateFlow(initialState)
    private val intents = Channel<Intent>(Channel.UNLIMITED)
    private val effectChannel = Channel<Effect>(Channel.BUFFERED)

    val state: StateFlow<State> = mutableState.asStateFlow()

    /** Each effect goes to exactly one collector. Effects wait here until someone collects. */
    val effects: Flow<Effect> = effectChannel.receiveAsFlow()

    init {
        scope.launch {
            for (intent in intents) handle(intent)
        }
    }

    fun dispatch(intent: Intent) {
        intents.trySend(intent)
    }

    /** Reacts to one intent, usually by calling [reduce] and sometimes [emit]. */
    protected abstract suspend fun handle(intent: Intent)

    /** Replaces the state with the result of [reducer], which must be a pure function. */
    protected fun reduce(reducer: (State) -> State) {
        mutableState.update(reducer)
    }

    protected suspend fun emit(effect: Effect) {
        effectChannel.send(effect)
    }
}
