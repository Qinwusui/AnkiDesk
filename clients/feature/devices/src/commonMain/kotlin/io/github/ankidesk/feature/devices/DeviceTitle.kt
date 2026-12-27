package io.github.ankidesk.feature.devices

import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.foundation.text.input.TextFieldState
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.StrokeJoin
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.window.Dialog
import io.github.ankidesk.domain.device.Device
import io.github.ankidesk.ui.designsystem.AnkiButton
import io.github.ankidesk.ui.designsystem.AnkiButtonVariant
import io.github.ankidesk.ui.designsystem.AnkiCard
import io.github.ankidesk.ui.designsystem.AnkiIcon
import io.github.ankidesk.ui.designsystem.AnkiText
import io.github.ankidesk.ui.designsystem.AnkiTextField
import io.github.ankidesk.ui.designsystem.AnkiTheme

@Composable
internal fun QuickConnectDevice(device: Device, state: DevicesUiState, strings: DevicesStrings, onIntent: (DevicesIntent) -> Unit) {
    val shape = RoundedCornerShape(AnkiTheme.dimens.radius)
    Row(
        Modifier
            .widthIn(max = 320.dp)
            .clip(shape)
            .background(AnkiTheme.colors.surface)
            .border(1.dp, AnkiTheme.colors.border, shape)
            .clickable(role = Role.Button) {
                onIntent(DevicesIntent.ConnectDevice(device.id, device.name, "", displays = 1))
            }.padding(start = 10.dp, end = 6.dp, top = 2.dp, bottom = 2.dp),
        verticalAlignment = Alignment.CenterVertically,
        horizontalArrangement = Arrangement.spacedBy(6.dp),
    ) {
        AnkiIcon(platformIcon(device.platform), tint = AnkiTheme.colors.primary, size = 16.dp)
        DeviceTitle(device, state, strings, onIntent)
    }
}

@Composable
internal fun DeviceTitle(
    device: Device,
    state: DevicesUiState,
    strings: DevicesStrings,
    onIntent: (DevicesIntent) -> Unit,
    modifier: Modifier = Modifier,
    detail: Boolean = false,
) {
    var editing by remember(state.user.id, device.id) { mutableStateOf(false) }
    val name = state.displayName(device)
    val suffix = deviceSuffix(device)
    val target = listOfNotNull(name, suffix).joinToString(" ")
    Row(modifier, verticalAlignment = Alignment.CenterVertically) {
        val style = if (detail) AnkiTheme.typography.title else AnkiTheme.typography.label
        BasicText(
            name,
            modifier = Modifier.weight(1f, fill = false),
            style = style.copy(color = AnkiTheme.colors.textPrimary),
            maxLines = if (detail) 2 else 1,
            overflow = TextOverflow.Ellipsis,
        )
        EditRemarkButton(strings.text("编辑设备备注：$target", "Edit nickname: $target")) { editing = true }
        if (suffix != null) {
            AnkiText(suffix, style = AnkiTheme.typography.body.copy(fontSize = 12.sp), color = AnkiTheme.colors.textSecondary)
        }
    }
    if (editing) {
        RemarkDialog(
            original = listOfNotNull(device.name, suffix).joinToString(" · "),
            remark = state.remarks[device.id].orEmpty(),
            strings = strings,
            onDismiss = { editing = false },
            onSave = {
                onIntent(DevicesIntent.SetDeviceRemark(device.id, it))
                editing = false
            },
        )
    }
}

@Composable
private fun EditRemarkButton(label: String, onClick: () -> Unit) {
    val color = AnkiTheme.colors.textSecondary
    Canvas(
        Modifier
            .size(44.dp)
            .clip(CircleShape)
            .clickable(role = Role.Button, onClick = onClick)
            .semantics { contentDescription = label },
    ) {
        val unit = size.width / 44f
        val outline =
            Path().apply {
                moveTo(14 * unit, 30 * unit)
                lineTo(15 * unit, 25 * unit)
                lineTo(26 * unit, 14 * unit)
                lineTo(30 * unit, 18 * unit)
                lineTo(19 * unit, 29 * unit)
                close()
            }
        drawPath(outline, color, style = Stroke(width = 1.7f * unit, join = StrokeJoin.Round))
        drawLine(color, Offset(23 * unit, 17 * unit), Offset(27 * unit, 21 * unit), strokeWidth = 1.7f * unit)
    }
}

@Composable
private fun RemarkDialog(original: String, remark: String, strings: DevicesStrings, onDismiss: () -> Unit, onSave: (String) -> Unit) {
    val field = remember { TextFieldState(remark) }
    val value = field.text.toString().trim()
    val valid = validRemark(value)
    Dialog(onDismissRequest = onDismiss) {
        AnkiCard(Modifier.fillMaxWidth().border(1.dp, AnkiTheme.colors.borderStrong, RoundedCornerShape(AnkiTheme.dimens.radius))) {
            Column(Modifier.verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(12.dp)) {
                AnkiText(strings.text("编辑设备备注", "Edit device nickname"), style = AnkiTheme.typography.title)
                AnkiText(original, color = AnkiTheme.colors.textSecondary)
                AnkiTextField(
                    state = field,
                    placeholder = strings.text("输入备注", "Enter nickname"),
                    accessibilityLabel = strings.text("设备备注", "Device nickname"),
                )
                if (valid) {
                    AnkiText(
                        strings.text("仅保存在本机，留空保存可恢复原名。", "Saved on this device only. Leave blank to restore the original name."),
                        color = AnkiTheme.colors.textSecondary,
                    )
                } else {
                    AnkiText(strings.text("请输入不超过 40 个字符的单行备注。", "Use one line of up to 40 characters."), color = AnkiTheme.colors.danger)
                }
                Row(Modifier.align(Alignment.End), horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    AnkiButton(strings.text("取消", "Cancel"), onDismiss, variant = AnkiButtonVariant.Secondary)
                    AnkiButton(strings.text("保存", "Save"), { onSave(value) }, enabled = valid)
                }
            }
        }
    }
}
