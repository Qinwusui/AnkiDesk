package io.github.ankidesk.feature.devices

import io.github.ankidesk.domain.device.Device
import io.github.ankidesk.domain.device.DevicePlatform
import io.github.ankidesk.domain.device.normalizeConnectCode

internal data class DevicesStrings(
    val isZh: Boolean = false,
    val title: String,
    val listMode: String,
    val cardsMode: String,
    val refresh: String,
    val signOut: String,
    val online: String,
    val offline: String,
    val thisDevice: String,
    val emptyTitle: String,
    val emptySubtitle: String,
    val selectHint: String,
    val platformLabel: String,
    val statusLabel: String,
    val deviceIdLabel: String,
    val lastSeenLabel: String,
    val controllerOnlyNotice: String,
    val revokeButton: String,
    val closeDetail: String,
    val neverSeen: String,
    val hostSectionTitle: String,
    val hostPasswordPlaceholder: String,
    val hostSavePasswordButton: String,
    val hostEnableLabel: String,
    val hostCaptureReady: String,
    val hostCaptureNotReady: String,
    val hostInputReady: String,
    val hostInputNotReady: String,
    val hostGrantCaptureButton: String,
    val hostOpenAccessibilityButton: String,
    val hostActiveGuestBanner: String,
    val hostDisconnectGuestButton: String,
    val hostPasswordRequiredHint: String,
    val connectSectionTitle: String,
    val connectPasswordPlaceholder: String,
    val connectForceRelayLabel: String,
    val connectButton: String,
    val connectOfflineHint: String,
)

internal fun devicesStrings(isZh: Boolean): DevicesStrings =
    if (isZh) {
        zhDevicesStrings()
    } else {
        enDevicesStrings()
    }

private fun zhDevicesStrings(): DevicesStrings =
    DevicesStrings(
        isZh = true,
        title = "我的设备",
        listMode = "列表",
        cardsMode = "卡片",
        refresh = "刷新",
        signOut = "退出登录",
        online = "在线",
        offline = "离线",
        thisDevice = "本设备",
        emptyTitle = "暂无已注册设备",
        emptySubtitle = "刷新后将自动注册当前设备。",
        selectHint = "选择左侧一台设备查看详情。",
        platformLabel = "系统平台",
        statusLabel = "状态",
        deviceIdLabel = "设备 ID",
        lastSeenLabel = "最近活跃",
        controllerOnlyNotice = "该平台仅支持作为控制端发起远程连接。",
        revokeButton = "移除此设备",
        closeDetail = "关闭",
        neverSeen = "刚刚",
        hostSectionTitle = "允许本机被控",
        hostPasswordPlaceholder = "设置本机访问密码",
        hostSavePasswordButton = "保存密码",
        hostEnableLabel = "开启被控服务",
        hostCaptureReady = "屏幕采集：就绪",
        hostCaptureNotReady = "屏幕采集：未授权",
        hostInputReady = "输入控制：就绪",
        hostInputNotReady = "输入控制：未授权",
        hostGrantCaptureButton = "授权屏幕录制",
        hostOpenAccessibilityButton = "开启无障碍输入",
        hostActiveGuestBanner = "当前正在被远程控制",
        hostDisconnectGuestButton = "断开控制端",
        hostPasswordRequiredHint = "请先保存本机访问密码后再开启被控。",
        connectSectionTitle = "发起远程控制",
        connectPasswordPlaceholder = "输入目标设备访问密码",
        connectForceRelayLabel = "使用备用连接方式",
        connectButton = "连接设备",
        connectOfflineHint = "目标设备当前离线。",
    )

private fun enDevicesStrings(): DevicesStrings =
    DevicesStrings(
        title = "Devices",
        listMode = "List",
        cardsMode = "Cards",
        refresh = "Refresh",
        signOut = "Sign out",
        online = "Online",
        offline = "Offline",
        thisDevice = "This device",
        emptyTitle = "No devices yet",
        emptySubtitle = "Refresh to register and load your devices.",
        selectHint = "Select a device to inspect its details.",
        platformLabel = "Platform",
        statusLabel = "Status",
        deviceIdLabel = "Device ID",
        lastSeenLabel = "Last seen",
        controllerOnlyNotice = "This device can control others and cannot be controlled.",
        revokeButton = "Revoke device",
        closeDetail = "Close",
        neverSeen = "Just now",
        hostSectionTitle = "Host this device",
        hostPasswordPlaceholder = "Set access password",
        hostSavePasswordButton = "Save password",
        hostEnableLabel = "Accept incoming connections",
        hostCaptureReady = "Screen capture: Ready",
        hostCaptureNotReady = "Screen capture: Permission required",
        hostInputReady = "Input injection: Ready",
        hostInputNotReady = "Input injection: Permission required",
        hostGrantCaptureButton = "Grant screen capture",
        hostOpenAccessibilityButton = "Enable Accessibility",
        hostActiveGuestBanner = "Remote guest currently connected",
        hostDisconnectGuestButton = "Disconnect guest",
        hostPasswordRequiredHint = "Save an access password before enabling hosting.",
        connectSectionTitle = "Remote control",
        connectPasswordPlaceholder = "Target device password",
        connectForceRelayLabel = "Use alternate connection",
        connectButton = "Connect",
        connectOfflineHint = "Target device is currently offline.",
    )

internal fun platformLabel(platform: DevicePlatform): String =
    when (platform) {
        DevicePlatform.MacOs -> "macOS"
        DevicePlatform.Windows -> "Windows"
        DevicePlatform.Linux -> "Linux"
        DevicePlatform.Android -> "Android"
        DevicePlatform.Ios -> "iOS"
    }

internal fun DevicesStrings.text(zh: String, en: String): String = if (isZh) zh else en

private const val SUFFIX_LENGTH = 4

internal fun deviceSuffix(device: Device): String? =
    (normalizeConnectCode(device.connectCode) ?: device.id).takeIf { it.length >= SUFFIX_LENGTH }?.takeLast(SUFFIX_LENGTH)
