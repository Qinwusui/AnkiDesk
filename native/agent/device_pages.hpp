#pragma once
#include <nlohmann/json.hpp>
#include <deque>
#include <vector>
#include <stdexcept>

namespace ad {
// A single snapshot can exceed a pipe frame. The Agent freezes the entire list
// once, then releases one page for each exact (serial, next index) credit. No
// credentials, backend cursor, or socket handle is exposed to the UI.
class DevicePages {
    using Json = nlohmann::json;
    std::deque<std::string> frames;
    unsigned serial = 0, next = 0;
    size_t expectedDevices = 0;
    static constexpr size_t limit = 32768;
    static constexpr size_t budget = 20 * 1024;

  public:
    bool pending() const { return !frames.empty(); }
    bool matchesReceipt(const Json &id, const Json &count) const {
        return serial && !pending() && id.is_number_unsigned() && id == serial &&
               count.is_number_unsigned() && count == expectedDevices;
    }
    void reset() {
        frames.clear();
        serial = next = 0;
        expectedDevices = 0;
    }
    std::string begin(Json snapshot) {
        reset();
        serial = snapshot.at("serial").get<unsigned>();
        struct List {
            const char *key, *count;
            size_t max;
            Json rows;
        };
        std::vector<List> lists{{"devices", "deviceCount", 16384, {}},
                                {"desktops", "desktopCount", 16384, {}},
                                {"fileHistory", "historyCount", 32, {}},
                                {"inboxGrants", "inboxCount", 32, {}},
                                {"transfers", "transferCount", 5, {}}};
        if (!serial || !snapshot.contains("devices"))
            throw std::runtime_error("invalid UI snapshot");
        for (auto &list : lists) {
            if (!snapshot.contains(list.key))
                continue;
            // A non-array is not an alternate representation of a list.
            auto &values = snapshot.at(list.key);
            if (!values.is_array() || values.size() > list.max)
                throw std::runtime_error("invalid UI list");
            list.rows = std::move(values);
            values = Json::array();
        }
        expectedDevices = lists.front().rows.size();
        size_t overhead = snapshot.dump().size() + 256;
        if (overhead >= limit)
            throw std::runtime_error("oversized UI metadata");
        size_t room = std::min(budget, limit - overhead);
        Json payload = std::move(snapshot);
        size_t bytes = 0, index = 0;
        auto flush = [&](bool more) {
            if (more || index) {
                for (const auto &list : lists)
                    if (list.rows.is_array())
                        payload[list.count] = list.rows.size();
            }
            if (more)
                payload["moreDevices"] = true;
            frames.push_back(payload.dump());
            if (!more)
                return;
            payload = {{"v", 1},
                       {"op", "device-page"},
                       {"serial", serial},
                       {"index", ++index},
                       {"devices", Json::array()}};
            for (const auto &list : lists)
                if (list.rows.is_array())
                    payload[list.key] = Json::array();
            room = budget;
            bytes = 0;
        };
        auto append = [&](const char *key, Json &list) {
            for (auto &row : list) {
                size_t length = row.dump().size() + 1;
                if (length > budget)
                    throw std::runtime_error("invalid UI row");
                if (bytes + length > room)
                    flush(true);
                payload[key].push_back(std::move(row));
                bytes += length;
            }
        };
        for (auto &list : lists)
            if (list.rows.is_array())
                append(list.key, list.rows);
        flush(false);
        return take(serial, 0);
    }
    std::string take(unsigned id, unsigned index) {
        if (!pending() || !id || id != serial || next != index || frames.front().size() >= limit)
            throw std::runtime_error("unexpected page credit");
        auto message = std::move(frames.front());
        frames.pop_front();
        ++next;
        return message;
    }
};
} // namespace ad
