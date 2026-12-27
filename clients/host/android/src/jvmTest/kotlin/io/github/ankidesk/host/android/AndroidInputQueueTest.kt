package io.github.ankidesk.host.android

import io.github.ankidesk.domain.session.RemoteInputCommand
import io.github.ankidesk.domain.session.RemoteMouseButton
import io.github.ankidesk.domain.session.RemoteTouchKind
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFalse
import kotlin.test.assertTrue

class AndroidInputQueueTest {
    @Test
    fun rightButtonIsAContextLongPressAtThePressPoint() {
        val sent = mutableListOf<RemoteInputCommand>()
        val input =
            AndroidInputQueue({ 0L }) { command, done ->
                sent += command
                done()
            }
        input.submit(RemoteInputCommand.MouseButton(RemoteMouseButton.Right, true, .2f, .3f))
        input.submit(RemoteInputCommand.MouseButton(RemoteMouseButton.Right, false, .4f, .5f))
        assertEquals(listOf<RemoteInputCommand>(RemoteInputCommand.TouchGesture(RemoteTouchKind.LongPress, .2f, .3f, .2f, .3f, 650)), sent)
    }

    @Test
    fun synchronousNativeDispatchFailureDoesNotStrandReleaseOrAdmitReplacement() {
        val input = AndroidInputQueue({ 0L }) { _, _ -> error("native dispatch connection lost") }
        input.submit(RemoteInputCommand.TouchGesture(RemoteTouchKind.Swipe, .1f, .1f, .9f, .9f, 5_000))
        val released = mutableListOf<Boolean>()
        input.release { released += it }
        assertEquals(listOf(false), released)
        assertTrue(input.quarantined)
        input.submit(RemoteInputCommand.Text("must stay isolated"))
        assertEquals(listOf(false), released)
    }

    @Test
    fun changingServiceObjectsCannotBypassAnUnknownNativeStroke() {
        val first = Any()
        val replacement = Any()
        val callbacks = mutableListOf<() -> Unit>()
        val firstSent = mutableListOf<RemoteInputCommand>()
        val replacementSent = mutableListOf<RemoteInputCommand>()
        val owner = AndroidInputOwner({ 0L }) { null }
        owner.bind(first) { command, done ->
            firstSent += command
            callbacks += done
        }
        owner.submit(first, RemoteInputCommand.TouchGesture(RemoteTouchKind.Swipe, .1f, .1f, .9f, .9f, 5_000), null)
        owner.unbind(first)
        owner.bind(replacement) { command, done ->
            replacementSent += command
            done()
        }
        owner.queue.nativeCompletionMissing(callbacks.single())
        owner.submit(replacement, RemoteInputCommand.Text("new service"), null)
        owner.unbind(first) // Obsolete unbind cannot alter replacement ownership.
        assertTrue(owner.queue.quarantined)
        assertTrue(replacementSent.isEmpty())
        callbacks.single()()
        owner.submit(replacement, RemoteInputCommand.Text("known completed"), null)
        assertEquals(listOf<RemoteInputCommand>(RemoteInputCommand.Text("known completed")), replacementSent)
    }

    @Test
    fun releaseAcknowledgesOnlyNativeCompletionAndMissingCallbackFailsClosed() {
        val callbacks = mutableListOf<() -> Unit>()
        val sent = mutableListOf<RemoteInputCommand>()
        val results = mutableListOf<Boolean>()
        val input =
            AndroidInputQueue({ 0L }) { command, done ->
                sent += command
                callbacks += done
            }
        input.submit(RemoteInputCommand.TouchGesture(RemoteTouchKind.LongPress, .4f, .5f, .4f, .5f, 650))
        input.release { results += it }
        assertTrue(results.isEmpty(), "Queue bookkeeping is not native UP acknowledgement")
        callbacks[0]()
        assertEquals(listOf(true), results)
        input.submit(RemoteInputCommand.TouchGesture(RemoteTouchKind.Swipe, .2f, .3f, .8f, .9f, 5_000))
        input.release { results += it }
        input.nativeCompletionMissing(callbacks[1])
        assertEquals(listOf(true, false), results, "Missing native callback must report failure, never a successful release")
        input.submit(RemoteInputCommand.Text("replacement service must share quarantine"))
        assertEquals(2, sent.size)
        callbacks[0]()
        assertTrue(input.quarantined, "An obsolete completed stroke must not unlock an unknown native stroke")
        callbacks[1]()
        assertFalse(input.quarantined)
        input.submit(RemoteInputCommand.Text("fresh after known native UP"))
        assertEquals(RemoteInputCommand.Text("fresh after known native UP"), sent.last())
    }

    @Test
    fun actualGeometryProviderInvalidatesHeldAndPendingWorkIncludingSameSizeRotation() {
        var geometry = AndroidDisplayGeometry(1080, 2400, 0)
        val sent = mutableListOf<RemoteInputCommand>()
        val callbacks = mutableListOf<() -> Unit>()
        val input =
            AndroidInputQueue({ 600L }, readGeometry = { geometry }) { command, done ->
                sent += command
                callbacks += done
            }
        input.submit(RemoteInputCommand.MouseButton(RemoteMouseButton.Left, true, .1f, .2f))
        geometry = AndroidDisplayGeometry(2400, 1080, 1)
        input.geometryChanged()
        input.submit(RemoteInputCommand.MouseButton(RemoteMouseButton.Left, false, .1f, .2f))
        assertTrue(sent.isEmpty(), "Rotation plus controller cleanup UP must not synthesize a gesture")
        val oldGeometry = geometry
        val stroke = RemoteInputCommand.TouchGesture(RemoteTouchKind.Swipe, .1f, .2f, .8f, .9f, 5_000)
        input.submit(stroke)
        input.submit(RemoteInputCommand.TouchGesture(RemoteTouchKind.Tap, .7f, .6f, .7f, .6f, 60))
        geometry = AndroidDisplayGeometry(2400, 1080, 3) // Same dimensions, different orientation.
        input.submit(RemoteInputCommand.Text("already posted before rotation"), oldGeometry)
        input.submit(RemoteInputCommand.Text("fresh geometry"))
        assertEquals(listOf<RemoteInputCommand>(stroke), sent)
        callbacks[0]()
        assertEquals(listOf(stroke, RemoteInputCommand.Text("fresh geometry")), sent)
        input.submit(RemoteInputCommand.Text("wait for fresh completion"))
        callbacks[0]()
        assertEquals(2, sent.size)
        callbacks[1]()
        assertEquals(RemoteInputCommand.Text("wait for fresh completion"), sent.last())
    }

    @Test
    fun replacementCannotOvertakeAnAcceptedNativeStrokeDuringCleanup() {
        val sent = mutableListOf<RemoteInputCommand>()
        val callbacks = mutableListOf<() -> Unit>()
        val input =
            AndroidInputQueue({ 0L }) { command, done ->
                sent += command
                callbacks += done
            }
        val stroke = RemoteInputCommand.TouchGesture(RemoteTouchKind.Swipe, .1f, .1f, .9f, .9f, 5_000)
        input.submit(stroke)
        input.submit(RemoteInputCommand.Text("discard old pending"))
        input.release()
        input.submit(RemoteInputCommand.Text("replacement"))
        assertEquals(
            listOf<RemoteInputCommand>(stroke),
            sent,
            "Release must wait for the accepted native stroke, not just forget its ticket",
        )
        callbacks[0]()
        assertEquals(listOf(stroke, RemoteInputCommand.Text("replacement")), sent)
        input.submit(RemoteInputCommand.Text("after replacement"))
        callbacks[0]()
        assertEquals(2, sent.size, "An obsolete native callback cannot complete replacement work")
        callbacks[1]()
        assertEquals(RemoteInputCommand.Text("after replacement"), sent.last())
    }

    @Test
    fun mouseDragBecomesOneBoundedGestureAndWheelWaitsForCompletion() {
        var clock = 0L
        val sent = mutableListOf<RemoteInputCommand>()
        val done = mutableListOf<() -> Unit>()
        val input =
            AndroidInputQueue({ clock }) { command, finish ->
                sent += command
                done += finish
            }
        input.submit(RemoteInputCommand.MouseButton(RemoteMouseButton.Left, true, .2f, .3f))
        input.submit(RemoteInputCommand.MovePointer(.5f, .6f))
        assertTrue(sent.isEmpty(), "down alone must not inject an unrelated tap")
        clock = 100_000
        input.submit(RemoteInputCommand.MouseButton(RemoteMouseButton.Left, false, .7f, .8f))
        val drag = sent.single() as RemoteInputCommand.TouchGesture
        assertEquals(RemoteTouchKind.Swipe, drag.kind)
        assertEquals(.2f, drag.startNormX)
        assertEquals(.8f, drag.endNormY)
        assertTrue(drag.durationMs in 20..5_000)
        val wheel = RemoteInputCommand.MouseWheel(.5f, .5f, 0f, 1f)
        input.submit(wheel)
        assertEquals(1, sent.size)
        done[0]()
        assertEquals(wheel, sent.last())
        input.release()
        input.submit(RemoteInputCommand.Text("replacement"))
        done[1]()
        assertEquals(RemoteInputCommand.Text("replacement"), sent.last(), "late old callback must not dequeue replacement work")
    }

    @Test
    fun textReplacesOnlySelectedUtf16Range() {
        assertEquals("alpha 中😀 omega", insertAtSelection("alpha SELECT omega", 6, 12, "中😀"))
        assertEquals("abc!", insertAtSelection("abc", -1, -1, "!"))
        assertEquals("aXc", insertAtSelection("abc", 2, 1, "X"))
    }

    @Test
    fun consentStartsCaptureImmediatelyAndFailedStartupRequiresFreshConsent() {
        val grants = ProjectionGrant<String>()
        var starts = 0
        assertFalse(
            grants.prepare("expiring-token") {
                starts++
                false
            },
        )
        assertEquals(1, starts)
        assertEquals(null, grants.grant)
        assertTrue(
            grants.prepare("fresh-token") {
                starts++
                true
            },
        )
        assertEquals(2, starts)
        assertEquals("fresh-token", grants.grant)
    }

    @Test
    fun lateOldProjectionStopCannotRevokeReplacementGrant() {
        val grants = ProjectionGrant<String>()
        val old = grants.replace("old-consent")
        val fresh = grants.replace("fresh-consent")
        assertFalse(grants.revoke(old))
        assertEquals("fresh-consent", grants.grant)
        assertTrue(grants.revoke(fresh))
        assertEquals(null, grants.grant)
        assertFalse(grants.revoke(fresh))
    }
}
