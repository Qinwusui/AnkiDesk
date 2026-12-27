#include "../agent/device_pages.hpp"
#include <cassert>
#include <iostream>
using Json = nlohmann::json;
static void reject(auto f) {
    try {
        f();
        assert(false);
    } catch (const std::runtime_error &) {
    }
}
int main() {
    ad::DevicePages pages;
    Json snapshot{
        {"v", 1}, {"serial", 7}, {"op", "snapshot"}, {"devices", Json::array()}, {"status", "online"}};
    assert(Json::parse(pages.begin(snapshot)) == snapshot && !pages.pending());
    assert(pages.matchesReceipt(7u, 0u));
    assert(!pages.matchesReceipt(7u, 1u) && !pages.matchesReceipt(8u, 0u));
    assert(!pages.matchesReceipt(7.0, 0u) && !pages.matchesReceipt(7u, 0.0));
    assert(!pages.matchesReceipt(7u, false) && !pages.matchesReceipt(7u, nullptr));
    for (unsigned i = 0; i < 1250; i++)
        snapshot["devices"].push_back({{"id", i}, {"name", std::string(120, 'a') + "设备🍎"}});
    snapshot["metadata"] = std::string(15000, 'b');
    auto first = pages.begin(snapshot);
    assert(first.size() < 32768 && pages.pending());
    assert(!pages.matchesReceipt(7u, 1250u));
    auto doc = Json::parse(first);
    auto merged = doc.at("devices");
    assert(doc.at("deviceCount") == 1250 && doc.at("moreDevices") == true);
    reject([&] { pages.take(8, 1); });
    reject([&] { pages.take(7, 0); });
    reject([&] { pages.take(7, 2); });
    unsigned n = 1;
    while (pages.pending()) {
        auto raw = pages.take(7, n);
        auto page = Json::parse(raw);
        assert(raw.size() < 32768 && page.at("index") == n && page.at("serial") == 7 &&
               !page.contains("metadata"));
        assert(page.value("moreDevices", false) == pages.pending());
        for (auto &row : page.at("devices"))
            merged.push_back(row);
        ++n;
    }
    assert(n > 5 && merged == snapshot.at("devices"));
    assert(pages.matchesReceipt(7u, 1250u) && !pages.matchesReceipt(7u, 1249u));
    reject([&] { pages.take(7, n); });
    pages.begin(snapshot);
    pages.reset();
    assert(!pages.matchesReceipt(7u, 1250u) && !pages.matchesReceipt(0u, 0u));
    reject([&] { pages.take(7, 1); });
    snapshot["fileHistory"] = Json::array();
    snapshot["transfers"] = Json::array();
    snapshot["inboxGrants"] = Json::array();
    for (int i = 0; i < 32; ++i)
        snapshot["inboxGrants"].push_back({{"peer", i}, {"folder", std::string(240, 'd')}});
    for (int i = 0; i < 32; ++i)
        snapshot["fileHistory"].push_back(std::string(380, 'h'));
    for (int i = 0; i < 5; ++i)
        snapshot["transfers"].push_back(std::string(3500, 't'));
    snapshot["desktops"] = Json::array();
    for (int i = 0; i < 200; ++i)
        snapshot["desktops"].push_back({{"sid", i}, {"metrics", std::string(450, 'x')}});
    doc = Json::parse(pages.begin(snapshot));
    auto desktops = doc.at("desktops"), history = doc.at("fileHistory"), transfers = doc.at("transfers");
    auto inbox = doc.at("inboxGrants");
    merged = doc.at("devices");
    bool viewOnly = false;
    for (unsigned i = 1; pages.pending(); ++i) {
        auto raw = pages.take(7, i);
        auto part = Json::parse(raw);
        assert(raw.size() < 32768 && part.at("desktopCount") == 200 && part.at("deviceCount") == 1250);
        viewOnly |= part.at("devices").empty() && !part.at("desktops").empty();
        for (auto &row : part.at("devices"))
            merged.push_back(row);
        for (auto &row : part.at("fileHistory"))
            history.push_back(row);
        assert(part.at("inboxCount") == 32);
        for (auto &row : part.at("inboxGrants"))
            inbox.push_back(row);
        for (auto &row : part.at("transfers"))
            transfers.push_back(row);
        for (auto &row : part.at("desktops"))
            desktops.push_back(row);
    }
    assert(history == snapshot.at("fileHistory") && transfers == snapshot.at("transfers"));
    assert(inbox == snapshot.at("inboxGrants"));
    snapshot["inboxGrants"].push_back("overflow");
    reject([&] { pages.begin(snapshot); });
    snapshot["inboxGrants"].erase(32);
    snapshot["fileHistory"].push_back("overflow");
    reject([&] { pages.begin(snapshot); });
    snapshot["fileHistory"].erase(32);
    assert(viewOnly && desktops == snapshot.at("desktops") && merged == snapshot.at("devices"));
    snapshot["metadata"] = std::string(32768, 'a');
    reject([&] { pages.begin(snapshot); });
    std::cout << "PASS device list pages: 1250 devices and 200 views, bounded frames, no repeated metadata, "
                 "stale credits "
                 "rejected\n";
}
