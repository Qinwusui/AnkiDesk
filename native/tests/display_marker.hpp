#pragma once
#include <cstdint>
#ifndef AD_PATTERN_ONLY
#error Test-only screen marker for synthetic decoder output
#endif
namespace fixture {
// Low 16 bits: one-based source sequence. High byte: luma of the independently
// encoded display stripe. For a single screen keep the existing UHD value.
inline uint32_t displayMarker(const uint8_t *row, bool indexed) {
    unsigned a = 0, b = 0;
    for (unsigned i = 0; i < 12; i++) {
        a |= unsigned(row[168 + 32 * i] > 128) << i;
        b |= unsigned(row[184 + 32 * i] > 128) << i;
    }
    if (row[96] < 180 || row[128] > 72 || (a ^ b) != 4095)
        return 0;
    return (a + 1) | (indexed ? (uint32_t(row[592]) << 16) : 0);
}
inline bool matchesDisplay(uint32_t marker, unsigned slot) {
    if (slot >= 3 || (marker & 0xffffu) < 1 || (marker & 0xffffu) > 4096)
        return false;
    auto luma = marker >> 16;
    return luma >= 20 + 72 * slot && luma <= 60 + 72 * slot;
}
} // namespace fixture
