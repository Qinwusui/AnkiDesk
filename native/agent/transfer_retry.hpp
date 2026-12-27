#pragma once
#include <string>
#include <vector>
#include <optional>
#include <cstdint>
namespace ad {
// signal.v1.EndReason for an attempt which has no final transfer receipt
// in flight. Closing a connection is not a decision on a file invitation.
constexpr const char *fileEndStatus(uint64_t reason, bool connected, bool resumableSender) {
    switch (reason) {
    case 2: // REJECTED
        return "declined";
    case 5: // NOT_AUTHORIZED
        return "auth-failed";
    case 6: // HOST_BUSY
        return "busy";
    case 7: // CODE_DISABLED
        return "code-disabled";
    case 1: // PEER_CLOSED
    case 3: // TARGET_OFFLINE
    case 4: // TIMEOUT
        if (resumableSender)
            return "paused";
        return connected ? "interrupted" : "failed";
    default:
        return "failed";
    }
}

// A resumable transfer never holds a credential, an approval or a live route.
// A retry needs a new lease, new proof and new destination confirmation.
struct RetryFile {
    std::string local, peer, job, path, manifest;
    uint64_t rate = 0;
    std::vector<std::string> additional{};
    bool paste = false;
    // Display-only watermark, never a resume cursor, grant or final receipt.
    // A missing summary (count == 0) is distinct from a zero-byte transfer.
    uint64_t total = 0, acknowledged = 0;
    uint32_t count = 0;
    // Local-only digest of the selected filesystem objects. An unbound task
    // must have its sources explicitly reselected before it can be resumed.
    std::string sourceId{};
    static bool bound(const std::string &value) {
        return value.size() == 64 && value.find_first_not_of("0123456789abcdef") == value.npos;
    }
    bool validSummary() const {
        return count ? count <= 100000 && count >= 1 + additional.size() && total <= INT64_MAX &&
                           acknowledged <= total
                     : !total && !acknowledged;
    }
};
} // namespace ad
