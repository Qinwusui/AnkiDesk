#pragma once
#include <chrono>
#include <cstdint>
namespace ad::transfer {
// A slow disk can take minutes to re-read a completed file. Keep the ordinary
// idle and confirmation timers short; only extend a known hash/receipt wait.
constexpr std::chrono::seconds verificationTimeout(uint64_t bytes) {
    constexpr uint64_t unit = 16u * 1024 * 1024;
    constexpr uint64_t maxExtra = 30 * 60;
    const uint64_t seconds = bytes / unit + (bytes % unit != 0);
    return std::chrono::seconds(190 + (seconds < maxExtra ? seconds : maxExtra));
}
} // namespace ad::transfer
