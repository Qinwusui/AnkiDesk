#pragma once
#include "session_signal.hpp"
#include <algorithm>
#include <chrono>
#include <set>
#include <nlohmann/json.hpp>
namespace ad {
// Display-only records, independent of retry checkpoints, grants and receipts.
// Use a local id rather than a peer's job id. Never store paths or credentials.
class FileHistory {
    using Json = nlohmann::json;
    Json rows = Json::array();
    static constexpr size_t countLimit = 32;
    static constexpr size_t byteLimit = 12288;
    static bool terminal(const Json &phase) {
        return phase == "complete" || phase == "cancelled" || phase == "declined" || phase == "failed" ||
               phase == "auth-failed" || phase == "interrupted";
    }
    static bool valid(const Json &row) {
        return row.is_object() && row.size() == 9 && auth::uuid(row.value("id", "")) &&
               auth::uuid(row.value("peer", "")) && row.at("name").is_string() &&
               row.at("name").get_ref<const std::string &>().size() <= 240 &&
               row.at("name").get_ref<const std::string &>().find_first_of("/\\") == std::string::npos &&
               terminal(row.at("phase")) && row.at("sender").is_boolean() && row.at("paste").is_boolean() &&
               row.at("at").is_number_unsigned() && row.at("total").is_number_unsigned() &&
               row.at("count").is_number_unsigned() && row.at("count") <= 100000;
    }

  public:
    const Json &entries() const { return rows; }
    void restore(const Json &items) {
        auth::require(items.is_array() && items.size() <= countLimit && items.dump().size() <= byteLimit);
        std::set<std::string> ids;
        for (auto &row : items)
            auth::require(valid(row) && ids.emplace(row.at("id").get<std::string>()).second);
        rows = items;
    }
    bool record(const Json &status) {
        if (!status.contains("phase") || !terminal(status.at("phase")))
            return false;
        auto name = status.value("name", "");
        if (name.size() > 240 || name.find_first_of("/\\") != std::string::npos)
            name.clear();
        auto time = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::system_clock::now().time_since_epoch())
                        .count();
        Json row{{"id", sessionSignal::newId()},
                 {"peer", status.at("peer")},
                 {"name", name},
                 {"phase", status.at("phase")},
                 {"sender", status.at("sender")},
                 {"paste", status.value("paste", false)},
                 {"at", uint64_t(time)},
                 {"total", status.value("total", uint64_t{})},
                 {"count", status.value("count", 0u)}};
        if (!valid(row))
            return false;
        rows.insert(rows.begin(), std::move(row));
        while (rows.size() > countLimit || rows.dump().size() > byteLimit)
            rows.erase(rows.end() - 1);
        return true;
    }
    bool remove(const std::string &id) {
        auto item =
            std::find_if(rows.begin(), rows.end(), [&](const auto &row) { return row.at("id") == id; });
        if (item == rows.end())
            return false;
        rows.erase(item);
        return true;
    }
    // Bind clear-all to the head seen at confirmation. A new entry invalidates it.
    bool clear(const std::string &head) {
        if (rows.empty() || rows.front().at("id") != head)
            return false;
        rows.clear();
        return true;
    }
};
} // namespace ad
