#pragma once
#include "send.hpp"

namespace ad::transfer {
// Sender-only binding for an ordered selection. NOT part of the manifest or
// the file protocol: network peers must not see filesystem identifiers. Moving
// the same roots is allowed. A copy is a new source, not proof of continuity.
// No extra content pass is needed on multi-GiB files. This detects replacement,
// not arbitrary in-place edits; validate the prefix and final SHA-256 as well.
class SourceObjects {
    Sha256 state;

  public:
    void add(uint64_t volume, uint64_t object, uint64_t born, uint64_t bornFraction,
             uint64_t modified, uint64_t modifiedFraction) {
        require(object != 0);
        std::array<unsigned char, 48> row{};
        size_t offset = 0;
        for (auto field : {volume, object, born, bornFraction, modified, modifiedFraction})
            for (unsigned i = 0; i < 8; ++i)
                row[offset++] = static_cast<unsigned char>(field >> (8 * i));
        state.add(row);
    }
    Digest value() const { return state.value(); }
};
} // namespace ad::transfer
