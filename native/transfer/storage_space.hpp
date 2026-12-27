#pragma once
#include "send.hpp"
namespace ad::transfer {
// This is local destination policy, never a wire error or a route hint.
constexpr uint64_t storageReserve = 2ULL << 30;
struct InsufficientSpace final : Interrupted {
    InsufficientSpace() : Interrupted("insufficient destination space") {}
};
inline void requireStorageSpace(uint64_t free, uint64_t pending) {
    if (free < storageReserve || pending > free - storageReserve)
        throw InsufficientSpace{};
}
} // namespace ad::transfer
