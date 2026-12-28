package io.github.ankidesk.session

import io.github.ankidesk.domain.session.PeerCapabilities
import io.github.ankidesk.domain.session.RemoteInputCommand
import io.github.ankidesk.domain.session.RemoteMouseButton
import io.github.ankidesk.domain.session.RemoteSystemAction
import io.github.ankidesk.domain.session.RemoteTouchKind
import io.github.ankidesk.proto.session.v1.HostCapabilities
import io.github.ankidesk.proto.session.v1.InputEvent
import io.github.ankidesk.proto.session.v1.KeyEvent
import io.github.ankidesk.proto.session.v1.MouseButton
import io.github.ankidesk.proto.session.v1.MouseButtonEvent
import io.github.ankidesk.proto.session.v1.MouseWheelEvent
import io.github.ankidesk.proto.session.v1.PointerMove
import io.github.ankidesk.proto.session.v1.SystemAction
import io.github.ankidesk.proto.session.v1.SystemActionEvent
import io.github.ankidesk.proto.session.v1.TextInputEvent
import io.github.ankidesk.proto.session.v1.TouchGestureEvent
import io.github.ankidesk.proto.session.v1.TouchGestureKind

internal fun PeerCapabilities.toProto(): HostCapabilities =
    HostCapabilities(
        screen_capture = screenCapture,
        pointer_input = pointerInput,
        keyboard_input = keyboardInput,
        touch_input = touchInput,
        text_input = textInput,
        system_actions = systemActions,
        display_width = displayWidth,
        display_height = displayHeight,
        video_codecs = videoCodecs,
        secure_attention = secureAttention,
    )

internal fun HostCapabilities.toDomain(): PeerCapabilities =
    PeerCapabilities(
        screenCapture = screen_capture,
        pointerInput = pointer_input,
        keyboardInput = keyboard_input,
        touchInput = touch_input,
        textInput = text_input,
        systemActions = system_actions,
        displayWidth = display_width,
        displayHeight = display_height,
        videoCodecs = video_codecs,
        secureAttention = secure_attention,
    )

internal fun RemoteInputCommand.encodeToChannelBytes(seq: Long): Pair<String, ByteArray> =
    when (this) {
        is RemoteInputCommand.MovePointer -> {
            "pointer" to PointerMove.ADAPTER.encode(PointerMove(seq = seq, norm_x = normX, norm_y = normY))
        }

        else -> {
            "input" to InputEvent.ADAPTER.encode(toProtoInputEvent())
        }
    }

internal fun RemoteInputCommand.toProtoInputEvent(): InputEvent =
    when (this) {
        is RemoteInputCommand.MouseButton -> {
            InputEvent(
                mouse_button = MouseButtonEvent(button = button.toProto(), down = down, norm_x = normX, norm_y = normY),
            )
        }

        is RemoteInputCommand.MouseWheel -> {
            InputEvent(
                mouse_wheel = MouseWheelEvent(delta_x = deltaX, delta_y = deltaY, norm_x = normX, norm_y = normY),
            )
        }

        is RemoteInputCommand.Key -> {
            InputEvent(key = KeyEvent(usb_hid_usage = usbHidUsage, down = down))
        }

        is RemoteInputCommand.TouchGesture -> {
            InputEvent(
                touch_gesture =
                    TouchGestureEvent(
                        kind = kind.toProto(),
                        start_norm_x = startNormX,
                        start_norm_y = startNormY,
                        end_norm_x = endNormX,
                        end_norm_y = endNormY,
                        duration_ms = durationMs,
                    ),
            )
        }

        is RemoteInputCommand.Text -> {
            InputEvent(text_input = TextInputEvent(text = text))
        }

        is RemoteInputCommand.SystemAction -> {
            InputEvent(system_action = SystemActionEvent(action = action.toProto()))
        }

        is RemoteInputCommand.MovePointer -> {
            error("MovePointer encodes as PointerMove")
        }
    }

internal fun InputEvent.toDomainCommand(): RemoteInputCommand? =
    when {
        mouse_button != null -> {
            val e = mouse_button!!
            RemoteInputCommand.MouseButton(e.button.toDomain(), e.down, e.norm_x, e.norm_y)
        }

        mouse_wheel != null -> {
            val e = mouse_wheel!!
            RemoteInputCommand.MouseWheel(e.delta_x, e.delta_y, e.norm_x, e.norm_y)
        }

        key != null -> {
            val e = key!!
            RemoteInputCommand.Key(e.usb_hid_usage, e.down)
        }

        touch_gesture != null -> {
            val e = touch_gesture!!
            RemoteInputCommand.TouchGesture(
                kind = e.kind.toDomain(),
                startNormX = e.start_norm_x,
                startNormY = e.start_norm_y,
                endNormX = e.end_norm_x,
                endNormY = e.end_norm_y,
                durationMs = e.duration_ms,
            )
        }

        text_input != null -> {
            RemoteInputCommand.Text(text_input!!.text)
        }

        system_action != null -> {
            system_action!!.action.toDomain()?.let { RemoteInputCommand.SystemAction(it) }
        }

        else -> {
            null
        }
    }

private fun RemoteMouseButton.toProto(): MouseButton =
    when (this) {
        RemoteMouseButton.Left -> MouseButton.MOUSE_BUTTON_LEFT
        RemoteMouseButton.Right -> MouseButton.MOUSE_BUTTON_RIGHT
        RemoteMouseButton.Middle -> MouseButton.MOUSE_BUTTON_MIDDLE
    }

private fun MouseButton.toDomain(): RemoteMouseButton =
    when (this) {
        MouseButton.MOUSE_BUTTON_RIGHT -> RemoteMouseButton.Right
        MouseButton.MOUSE_BUTTON_MIDDLE -> RemoteMouseButton.Middle
        else -> RemoteMouseButton.Left
    }

private fun RemoteTouchKind.toProto(): TouchGestureKind =
    when (this) {
        RemoteTouchKind.Tap -> TouchGestureKind.TOUCH_GESTURE_KIND_TAP
        RemoteTouchKind.LongPress -> TouchGestureKind.TOUCH_GESTURE_KIND_LONG_PRESS
        RemoteTouchKind.Swipe -> TouchGestureKind.TOUCH_GESTURE_KIND_SWIPE
    }

private fun TouchGestureKind.toDomain(): RemoteTouchKind =
    when (this) {
        TouchGestureKind.TOUCH_GESTURE_KIND_LONG_PRESS -> RemoteTouchKind.LongPress
        TouchGestureKind.TOUCH_GESTURE_KIND_SWIPE -> RemoteTouchKind.Swipe
        else -> RemoteTouchKind.Tap
    }

private fun RemoteSystemAction.toProto(): SystemAction =
    when (this) {
        RemoteSystemAction.Back -> SystemAction.SYSTEM_ACTION_BACK
        RemoteSystemAction.Home -> SystemAction.SYSTEM_ACTION_HOME
        RemoteSystemAction.Recents -> SystemAction.SYSTEM_ACTION_RECENTS
        RemoteSystemAction.CtrlAltDel -> SystemAction.SYSTEM_ACTION_CTRL_ALT_DEL
    }

private fun SystemAction.toDomain(): RemoteSystemAction? =
    when (this) {
        SystemAction.SYSTEM_ACTION_BACK -> RemoteSystemAction.Back
        SystemAction.SYSTEM_ACTION_HOME -> RemoteSystemAction.Home
        SystemAction.SYSTEM_ACTION_RECENTS -> RemoteSystemAction.Recents
        SystemAction.SYSTEM_ACTION_CTRL_ALT_DEL -> RemoteSystemAction.CtrlAltDel
        SystemAction.SYSTEM_ACTION_UNSPECIFIED -> null
    }
