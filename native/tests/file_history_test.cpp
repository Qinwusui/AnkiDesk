#include "../agent/file_history.hpp"
#include <cassert>
#include <iostream>
using Json = nlohmann::json;
int main() {
    assert(sodium_init() >= 0);
    ad::FileHistory history;
    Json status{{"peer", ad::sessionSignal::newId()},
                {"sender", true},
                {"phase", "sending"},
                {"name", "data.bin"},
                {"sid", "not retained"},
                {"job", "not retained"},
                {"path", "not retained"},
                {"destination", "not retained"},
                {"nonce", "not retained"},
                {"total", uint64_t{10} << 30},
                {"count", 7u}};
    assert(!history.record(status));
    status["phase"] = "complete";
    for (int i = 0; i < 42; ++i)
        assert(history.record(status));
    assert(history.entries().size() == 32 &&
           history.entries().dump().find("not retained") == std::string::npos);
    auto head = history.entries().front().at("id").get<std::string>();
    assert(history.record(status) && !history.clear(head));
    assert(history.remove(head) && !history.remove(head));
    for (int i = 0; i < 42; i++) {
        status["name"] = std::string(240, 'x');
        assert(history.record(status));
    }
    assert(history.entries().dump().size() <= 12288 && history.entries().size() < 32);
    ad::FileHistory restored;
    restored.restore(Json::from_cbor(Json::to_cbor(history.entries())));
    assert(restored.entries() == history.entries());
    auto row = history.entries().front();
    try {
        restored.restore(Json::array({row, row}));
        assert(false);
    } catch (const ad::auth::Invalid &) {
    }
    row["name"] = "/not/a/file";
    try {
        restored.restore(Json::array({row}));
        assert(false);
    } catch (const ad::auth::Invalid &) {
    }
    assert(restored.clear(head = restored.entries().front().at("id").get<std::string>()) &&
           restored.entries().empty());
    std::cout
        << "PASS bounded file history, strict schema, scoped removal, no paths, credentials or receipts\n";
}
