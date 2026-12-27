package io.github.ankidesk.ui.mvi

import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.cancel
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.first
import kotlinx.coroutines.flow.take
import kotlinx.coroutines.flow.toList
import kotlinx.coroutines.test.runTest
import kotlin.test.Test
import kotlin.test.assertEquals

private data class CounterState(val count: Int = 0)

private sealed interface CounterIntent {
    data object Increment : CounterIntent

    data object Double : CounterIntent

    data class Add(val amount: Int) : CounterIntent

    /** Adds after a delay, to check that later intents wait for it. */
    data class SlowAdd(val amount: Int) : CounterIntent

    data object Announce : CounterIntent
}

private data class Announced(val count: Int)

private class CounterStore(scope: CoroutineScope) : Store<CounterState, CounterIntent, Announced>(CounterState(), scope) {
    override suspend fun handle(intent: CounterIntent) {
        when (intent) {
            CounterIntent.Increment -> {
                reduce { it.copy(count = it.count + 1) }
            }

            CounterIntent.Double -> {
                reduce { it.copy(count = it.count * 2) }
            }

            is CounterIntent.Add -> {
                reduce { it.copy(count = it.count + intent.amount) }
            }

            is CounterIntent.SlowAdd -> {
                delay(1_000)
                reduce { it.copy(count = it.count + intent.amount) }
            }

            CounterIntent.Announce -> {
                emit(Announced(state.value.count))
            }
        }
    }
}

class StoreTest {
    @Test
    fun startsWithTheInitialState() =
        runTest {
            assertEquals(CounterState(0), CounterStore(backgroundScope).state.value)
        }

    @Test
    fun handlesIntentsInDispatchOrder() =
        runTest {
            val store = CounterStore(backgroundScope)
            store.dispatch(CounterIntent.Increment)
            store.dispatch(CounterIntent.Add(5))
            store.dispatch(CounterIntent.Double)
            store.dispatch(CounterIntent.Announce)
            // (0 + 1 + 5) * 2. Any other order gives a different number.
            assertEquals(Announced(12), store.effects.first())
            assertEquals(CounterState(12), store.state.value)
        }

    @Test
    fun laterIntentsWaitForASuspendedOne() =
        runTest {
            val store = CounterStore(backgroundScope)
            store.dispatch(CounterIntent.SlowAdd(3))
            store.dispatch(CounterIntent.Double)
            store.dispatch(CounterIntent.Announce)
            // Doubling before the slow add finished would give 3 instead of 6.
            assertEquals(Announced(6), store.effects.first())
        }

    @Test
    fun effectsWaitForACollectorAndArriveOnce() =
        runTest {
            val store = CounterStore(backgroundScope)
            store.dispatch(CounterIntent.Announce)
            store.dispatch(CounterIntent.Increment)
            store.dispatch(CounterIntent.Announce)
            store.state.first { it.count == 1 }
            assertEquals(listOf(Announced(0), Announced(1)), store.effects.take(2).toList())
        }

    @Test
    fun ignoresIntentsAfterTheScopeIsCancelled() =
        runTest {
            val scope = CoroutineScope(Job())
            val store = CounterStore(scope)
            scope.cancel()
            store.dispatch(CounterIntent.Increment)
            assertEquals(CounterState(0), store.state.value)
        }
}
