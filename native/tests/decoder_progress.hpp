#pragma once
#if !defined(AD_PATTERN_ONLY) || !defined(_WIN32)
#error Only for synthetic Windows decoder tests
#endif
#include <atomic>
#include <cstdint>

// Both processes map the same naturally aligned word. Only this diagnostic
// word may be inspected before the response event; all other reply fields
// belong to the codec until then. These numbers are not frame counters.
namespace video::decode::lab {
enum class Step : uint32_t { queued, prepare, input, output, surface, resize, copy, readback, markerCopy, markerFlush,
                             markerWait, markerMap, markerUnmap, present, device, reply };
static_assert(std::atomic_ref<uint32_t>::is_always_lock_free);
static_assert(std::atomic_ref<uint32_t>::required_alignment <= alignof(uint32_t));
inline void record(uint32_t &word, Step step) {
    std::atomic_ref<uint32_t>(word).store(static_cast<uint32_t>(step), std::memory_order_release);
}
inline const char *snapshot(uint32_t &word) {
    constexpr const char *labels[] = {"queued", "prepare", "input", "output", "surface", "resize", "copy",
                                      "readback", "marker-copy", "marker-flush", "marker-wait", "marker-map",
                                      "marker-unmap", "present", "device", "reply"};
    static_assert(sizeof(labels) / sizeof(labels[0]) == uint32_t(Step::reply) + 1);
    auto index = std::atomic_ref<uint32_t>(word).load(std::memory_order_acquire);
    return index < sizeof(labels) / sizeof(labels[0]) ? labels[index] : "invalid";
}
// Only the helper's synchronous processing loop installs this observer.
struct Progress {
    static inline thread_local Progress *current = nullptr;
    uint32_t &word;
    Step delayAt;
    uint32_t delayMs;
    Progress(uint32_t &value, uint32_t stage, uint32_t delay)
        : word(value), delayAt(static_cast<Step>(stage)), delayMs(delay) {
        current = this;
    }
    Progress(const Progress &) = delete;
    ~Progress() { current = nullptr; }
};
inline void step(Step stage) {
    auto *p = Progress::current;
    if (!p)
        return;
    record(p->word, stage);
    if (stage == p->delayAt && p->delayMs) {
        Sleep(p->delayMs);
        p->delayMs = 0;
    }
}
} // namespace video::decode::lab
