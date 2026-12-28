#pragma once
#include <array>
#include <cstdint>

namespace ad::input {
// Explicit choices in the focused viewer, not OS-wide key remapping. The peer
// platform comes from the Agent's device list, never the peer's display name.
enum class KeyTarget { desktop, desktopSecure, mac, android, androidNavigation };
inline KeyTarget keyTarget(bool mobile, bool mac, bool navigation, bool secureAttention = false) {
    if (mobile && !mac)
        return navigation ? KeyTarget::androidNavigation : KeyTarget::android;
    if (mac && !mobile)
        return KeyTarget::mac;
    return secureAttention ? KeyTarget::desktopSecure : KeyTarget::desktop;
}
inline bool mobileTarget(KeyTarget target) {
    return target == KeyTarget::android || target == KeyTarget::androidNavigation;
}
struct Shortcut {
    const char *label;
    unsigned usage, action;
    bool edit;
};
// USB HID page 7 or session.v1.SystemAction, never caller-supplied key lists.
inline constexpr std::array<Shortcut, 13> shortcuts{{
    {"返回", 0, 1, false}, {"主屏幕", 0, 2, false}, {"最近任务", 0, 3, false},
    {"全选", 4, 0, true}, {"复制", 6, 0, true}, {"剪切", 27, 0, true}, {"粘贴", 25, 0, true},
    {"撤销", 29, 0, true}, {"回车", 40, 0, false}, {"Tab", 43, 0, false},
    {"Esc", 41, 0, false}, {"退格", 42, 0, false}, {"Ctrl+Alt+Del", 0, 4, false},
}};
inline const Shortcut *shortcut(KeyTarget target, unsigned index) {
    if (index >= shortcuts.size())
        return nullptr;
    auto &item = shortcuts[index];
    if (item.action == 4)
        return target == KeyTarget::desktopSecure ? &item : nullptr;
    return item.action && target != KeyTarget::androidNavigation ? nullptr : &item;
}
inline unsigned editingModifier(KeyTarget target) { return target == KeyTarget::mac ? 0xe3 : 0xe0; }
} // namespace ad::input
