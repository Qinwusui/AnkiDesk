package io.github.ankidesk.feature.devices

import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.defaultMinSize
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.semantics.selected
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.unit.dp
import io.github.ankidesk.domain.session.TrackpadSensitivity
import io.github.ankidesk.domain.session.VideoQualityPreset
import io.github.ankidesk.ui.designsystem.AnkiButton
import io.github.ankidesk.ui.designsystem.AnkiButtonVariant
import io.github.ankidesk.ui.designsystem.AnkiCard
import io.github.ankidesk.ui.designsystem.AnkiIcon
import io.github.ankidesk.ui.designsystem.AnkiIconType
import io.github.ankidesk.ui.designsystem.AnkiSwitch
import io.github.ankidesk.ui.designsystem.AnkiText
import io.github.ankidesk.ui.designsystem.AnkiTheme

internal enum class DevicesNavLayout { BottomBar, Rail, Sidebar }

private fun navIcon(page: DevicesPage): AnkiIconType =
    when (page) {
        DevicesPage.Remote -> AnkiIconType.Plug
        DevicesPage.Devices -> AnkiIconType.Grid
        DevicesPage.Settings -> AnkiIconType.Settings
    }

@Composable
internal fun DevicesNavigation(
    page: DevicesPage,
    onPage: (DevicesPage) -> Unit,
    strings: DevicesStrings,
    state: DevicesUiState,
    layout: DevicesNavLayout,
    modifier: Modifier = Modifier,
) {
    val entries =
        listOf(
            DevicesPage.Remote to strings.text("远控", "Remote"),
            DevicesPage.Devices to strings.text("设备", "Devices"),
            DevicesPage.Settings to strings.text("设置", "Settings"),
        )
    when (layout) {
        DevicesNavLayout.Sidebar -> {
            Column(
                modifier
                    .clip(RoundedCornerShape(14.dp))
                    .background(AnkiTheme.colors.rail)
                    .border(1.dp, AnkiTheme.colors.border, RoundedCornerShape(14.dp))
                    .padding(14.dp),
                verticalArrangement = Arrangement.spacedBy(20.dp),
            ) {
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                    BrandMark()
                    AnkiText("AnkiDesk", style = AnkiTheme.typography.title)
                }
                Column(Modifier.weight(1f).verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(6.dp)) {
                    entries.forEach { (target, label) ->
                        val active = target == page
                        val shape = RoundedCornerShape(10.dp)
                        Row(
                            Modifier
                                .fillMaxWidth()
                                .clip(shape)
                                .background(if (active) AnkiTheme.colors.accentTint else AnkiTheme.colors.rail)
                                .then(if (active) Modifier.border(1.dp, AnkiTheme.colors.accentBorder, shape) else Modifier)
                                .semantics { this.selected = active }
                                .clickable(role = Role.Button) { onPage(target) }
                                .defaultMinSize(minHeight = 44.dp)
                                .padding(horizontal = 12.dp, vertical = 10.dp),
                            verticalAlignment = Alignment.CenterVertically,
                            horizontalArrangement = Arrangement.spacedBy(10.dp),
                        ) {
                            AnkiIcon(
                                navIcon(target),
                                tint = if (active) AnkiTheme.colors.primary else AnkiTheme.colors.textSecondary,
                                size = 18.dp,
                            )
                            AnkiText(
                                label,
                                style = AnkiTheme.typography.label,
                                color = if (active) AnkiTheme.colors.primary else AnkiTheme.colors.textPrimary,
                            )
                        }
                    }
                }
                AnkiText(state.user.email, color = AnkiTheme.colors.textSecondary)
            }
        }

        DevicesNavLayout.Rail -> {
            Column(
                modifier
                    .clip(RoundedCornerShape(14.dp))
                    .background(AnkiTheme.colors.rail)
                    .border(1.dp, AnkiTheme.colors.border, RoundedCornerShape(14.dp))
                    .padding(8.dp),
                verticalArrangement = Arrangement.spacedBy(10.dp),
                horizontalAlignment = Alignment.CenterHorizontally,
            ) {
                BrandMark()
                entries.forEach { (target, label) ->
                    NavChip(navIcon(target), label, target == page, { onPage(target) }, Modifier.fillMaxWidth())
                }
            }
        }

        DevicesNavLayout.BottomBar -> {
            Row(
                modifier
                    .fillMaxWidth()
                    .clip(RoundedCornerShape(14.dp))
                    .background(AnkiTheme.colors.rail)
                    .border(1.dp, AnkiTheme.colors.border, RoundedCornerShape(14.dp))
                    .padding(5.dp),
                horizontalArrangement = Arrangement.spacedBy(6.dp),
            ) {
                entries.forEach { (target, label) ->
                    NavChip(navIcon(target), label, target == page, { onPage(target) }, Modifier.weight(1f))
                }
            }
        }
    }
}

@Composable
private fun NavChip(icon: AnkiIconType, label: String, selected: Boolean, onClick: () -> Unit, modifier: Modifier = Modifier) {
    val shape = RoundedCornerShape(10.dp)
    val tint = if (selected) AnkiTheme.colors.primary else AnkiTheme.colors.textSecondary
    Column(
        modifier
            .clip(shape)
            .background(if (selected) AnkiTheme.colors.accentTint else AnkiTheme.colors.rail)
            .then(if (selected) Modifier.border(1.dp, AnkiTheme.colors.accentBorder, shape) else Modifier)
            .semantics { this.selected = selected }
            .clickable(role = Role.Button, onClick = onClick)
            .defaultMinSize(minHeight = 46.dp)
            .padding(horizontal = 8.dp, vertical = 6.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.spacedBy(3.dp, Alignment.CenterVertically),
    ) {
        AnkiIcon(icon, tint = tint, size = 18.dp)
        AnkiText(
            label,
            style = AnkiTheme.typography.label,
            color = if (selected) AnkiTheme.colors.primary else AnkiTheme.colors.textSecondary,
        )
    }
}

@Composable
private fun BrandMark() {
    Box(
        Modifier
            .size(34.dp)
            .clip(RoundedCornerShape(9.dp))
            .background(AnkiTheme.colors.primary),
        contentAlignment = Alignment.Center,
    ) {
        AnkiText("AD", color = AnkiTheme.colors.onPrimary, style = AnkiTheme.typography.label)
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
internal fun DevicesPreferences(
    state: DevicesUiState,
    strings: DevicesStrings,
    isZh: Boolean,
    onToggleLanguage: () -> Unit,
    darkTheme: Boolean,
    onToggleTheme: () -> Unit,
    onSignOut: () -> Unit,
    onSensitivityChanged: (Int) -> Unit,
    platformSettings: (@Composable () -> Unit)?,
    navigation: (@Composable () -> Unit)? = null,
    qualityPreset: VideoQualityPreset = VideoQualityPreset.Smart,
    onQualityPresetChanged: ((VideoQualityPreset) -> Unit)? = null,
    autoClipboard: Boolean? = null,
    onAutoClipboardChanged: ((Boolean) -> Unit)? = null,
    orientationLock: String? = null,
    onOrientationLockChanged: ((String) -> Unit)? = null,
    displayScaleMode: String? = null,
    onDisplayScaleModeChanged: ((String) -> Unit)? = null,
    proxySummary: String? = null,
    proxyDegraded: Boolean = false,
    onOpenProxySettings: (() -> Unit)? = null,
    onRetryProxy: (() -> Unit)? = null,
) {
    Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState()), verticalArrangement = Arrangement.spacedBy(16.dp)) {
        navigation?.invoke()
        PageError(state.issue, strings)
        PageHeading(strings.text("设置", "Settings"), strings.text("让 AnkiDesk 更适合你", "Make AnkiDesk feel at home"))
        if (onQualityPresetChanged != null || onAutoClipboardChanged != null || onOrientationLockChanged != null || onDisplayScaleModeChanged != null) {
            AnkiCard(Modifier.fillMaxWidth()) {
                Column(verticalArrangement = Arrangement.spacedBy(14.dp)) {
                    AnkiText(strings.text("远程控制体验", "Remote control"), style = AnkiTheme.typography.label)
                    if (onQualityPresetChanged != null) {
                        Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                            AnkiText(strings.text("默认画质", "Default quality"), color = AnkiTheme.colors.textSecondary)
                            FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                                listOf(
                                    VideoQualityPreset.Smart to strings.text("智能", "Smart"),
                                    VideoQualityPreset.Smooth to strings.text("流畅", "Smooth"),
                                    VideoQualityPreset.Detail to strings.text("高清", "Detail"),
                                ).forEach { (preset, label) ->
                                    AnkiButton(
                                        label,
                                        { onQualityPresetChanged(preset) },
                                        variant = if (qualityPreset == preset) AnkiButtonVariant.Primary else AnkiButtonVariant.Secondary,
                                    )
                                }
                            }
                        }
                    }
                    if (autoClipboard != null && onAutoClipboardChanged != null) {
                        Row(
                            Modifier.fillMaxWidth(),
                            horizontalArrangement = Arrangement.SpaceBetween,
                            verticalAlignment = Alignment.CenterVertically,
                        ) {
                            AnkiText(strings.text("双向自动同步剪贴板", "Auto-sync clipboard"), Modifier.weight(1f))
                            AnkiSwitch(
                                autoClipboard,
                                onAutoClipboardChanged,
                                accessibilityLabel = strings.text("双向自动同步剪贴板", "Auto-sync clipboard"),
                            )
                        }
                    }
                    if (orientationLock != null && onOrientationLockChanged != null) {
                        Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                            AnkiText(strings.text("默认屏幕方向", "Default orientation"), color = AnkiTheme.colors.textSecondary)
                            FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                                listOf(
                                    "auto_landscape" to strings.text("自动横屏", "Auto landscape"),
                                    "landscape" to strings.text("锁定横屏", "Landscape"),
                                    "portrait" to strings.text("锁定竖屏", "Portrait"),
                                    "sensor" to strings.text("跟随系统", "Sensor"),
                                ).forEach { (key, label) ->
                                    AnkiButton(
                                        label,
                                        { onOrientationLockChanged(key) },
                                        variant = if (orientationLock == key) AnkiButtonVariant.Primary else AnkiButtonVariant.Secondary,
                                    )
                                }
                            }
                        }
                    }
                    if (displayScaleMode != null && onDisplayScaleModeChanged != null) {
                        Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                            AnkiText(strings.text("默认画面比例", "Default display scale"), color = AnkiTheme.colors.textSecondary)
                            FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(8.dp)) {
                                listOf(
                                    "fit" to strings.text("适应", "Fit"),
                                    "fill" to strings.text("填充", "Fill"),
                                    "one_to_one" to "1:1",
                                ).forEach { (key, label) ->
                                    AnkiButton(
                                        label,
                                        { onDisplayScaleModeChanged(key) },
                                        variant = if (displayScaleMode == key) AnkiButtonVariant.Primary else AnkiButtonVariant.Secondary,
                                    )
                                }
                            }
                        }
                    }
                }
            }
        }
        TrackpadSensitivityCard(state.trackpadSensitivity, strings, onSensitivityChanged)
        if (onOpenProxySettings != null) {
            AnkiCard(Modifier.fillMaxWidth()) {
                Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                    Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        AnkiIcon(AnkiIconType.Globe, tint = if (proxyDegraded) AnkiTheme.colors.danger else AnkiTheme.colors.primary, size = 18.dp)
                        AnkiText(strings.text("网络代理", "Network Proxy"), style = AnkiTheme.typography.label)
                    }
                    AnkiText(
                        proxySummary ?: strings.text("直连", "Direct"),
                        color = if (proxyDegraded) AnkiTheme.colors.danger else AnkiTheme.colors.textSecondary,
                    )
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        if (proxyDegraded && onRetryProxy != null) {
                            AnkiButton(
                                strings.text("重新测试", "Retry"),
                                onRetryProxy,
                                variant = AnkiButtonVariant.Secondary,
                            )
                        }
                        AnkiButton(
                            strings.text("配置代理", "Configure proxy"),
                            onOpenProxySettings,
                            variant = AnkiButtonVariant.Secondary,
                            icon = AnkiIconType.Settings,
                        )
                    }
                }
            }
        }
        platformSettings?.invoke()
        AnkiCard(Modifier.fillMaxWidth()) {
            Column(verticalArrangement = Arrangement.spacedBy(16.dp)) {
                PreferenceRow(
                    AnkiIconType.Globe,
                    strings.text("语言", "Language"),
                    if (isZh) "简体中文" else "English",
                    strings.text("切换为 English", "Switch to 中文"),
                    onToggleLanguage,
                )
                PreferenceRow(
                    if (darkTheme) AnkiIconType.Moon else AnkiIconType.Sun,
                    strings.text("外观", "Appearance"),
                    if (darkTheme) strings.text("深色", "Dark") else strings.text("浅色", "Light"),
                    if (darkTheme) strings.text("使用浅色", "Use light") else strings.text("使用深色", "Use dark"),
                    onToggleTheme,
                )
            }
        }
        AnkiCard(Modifier.fillMaxWidth()) {
            Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
                Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    AnkiIcon(AnkiIconType.Shield, tint = AnkiTheme.colors.primary, size = 18.dp)
                    AnkiText(strings.text("账户", "Account"), style = AnkiTheme.typography.label)
                }
                AnkiText(state.user.email)
                AnkiText(
                    strings.text("退出后，本机将停止接受远程连接。", "Signing out stops remote access to this device."),
                    color = AnkiTheme.colors.textSecondary,
                )
                AnkiButton(strings.signOut, onSignOut, variant = AnkiButtonVariant.Danger, icon = AnkiIconType.Logout)
            }
        }
    }
}

@Composable
private fun TrackpadSensitivityCard(percent: Int, strings: DevicesStrings, onChange: (Int) -> Unit) {
    AnkiCard(Modifier.fillMaxWidth()) {
        Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
            AnkiText(strings.text("虚拟指针灵敏度", "Pointer sensitivity"), style = AnkiTheme.typography.label)
            AnkiText(
                strings.text("调整单指滑动时远端光标的移动速度。", "Adjust how fast one-finger swipes move the remote pointer."),
                color = AnkiTheme.colors.textSecondary,
            )
            Row(Modifier.fillMaxWidth(), horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                AnkiButton(
                    strings.text("降低", "Slower"),
                    { onChange(percent - TrackpadSensitivity.STEP_PERCENT) },
                    enabled = percent > TrackpadSensitivity.MIN_PERCENT,
                    variant = AnkiButtonVariant.Secondary,
                )
                AnkiText("$percent%", Modifier.weight(1f))
                AnkiButton(
                    strings.text("提高", "Faster"),
                    { onChange(percent + TrackpadSensitivity.STEP_PERCENT) },
                    enabled = percent < TrackpadSensitivity.MAX_PERCENT,
                    variant = AnkiButtonVariant.Secondary,
                )
            }
        }
    }
}

@Composable
private fun PreferenceRow(icon: AnkiIconType, title: String, value: String, action: String, onAction: () -> Unit) {
    Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            AnkiIcon(icon, tint = AnkiTheme.colors.primary, size = 18.dp)
            AnkiText(title, style = AnkiTheme.typography.label)
        }
        AnkiText(value, color = AnkiTheme.colors.textSecondary)
        AnkiButton(action, onAction, variant = AnkiButtonVariant.Secondary, icon = icon)
    }
}
