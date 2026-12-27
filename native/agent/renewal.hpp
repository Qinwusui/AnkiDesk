#pragma once
namespace ad {
// Only the durability level crosses the local UI boundary, never a token.
enum class RenewalCommit { clean, journal, memory };
} // namespace ad
