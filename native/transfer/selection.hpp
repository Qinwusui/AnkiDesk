#pragma once
#include "batch.hpp"
#include <memory>
#include <set>
#include <utility>
// Combine independent local selections without inventing parent paths or
// exposing absolute paths to a peer. Each source retains its original handles,
// order, and identity checks. Parent indexes in the wire manifest are global.
namespace ad::transfer {
class Selection : public Source {
    struct Root {
        size_t base;
        std::unique_ptr<DiskSource> files;
    };
    std::vector<Root> roots;
    DiskSource *current = nullptr;

  public:
    Manifest manifest;
    Selection(const std::string &primary, const std::vector<std::string> &extra) {
        require(extra.size() < 64);
        std::set<std::u16string> names;
        std::set<std::string> paths;
        auto add = [&](const std::string &path) {
            require(!path.empty() && paths.insert(path).second);
            auto files = std::make_unique<DiskSource>(path);
            const size_t base = manifest.entries.size();
            for (const auto &entry : files->manifest.entries) {
                auto item = entry;
                if (item.parent < 0) {
                    uint32_t suffix = 0;
                    while (!names.insert(item.name).second)
                        item.name = publishedName(entry, ++suffix);
                } else
                    item.parent += int(base);
                manifest.add(std::move(item));
            }
            roots.push_back({base, std::move(files)});
        };
        add(primary);
        for (const auto &path : extra)
            add(path);
    }
    std::string sourceId() const {
        Sha256 local;
        local.add(manifest.hash.value());
        for (const auto &root : roots)
            local.add(root.files->objects.value());
        return hex(local.value());
    }
    void open(size_t index, const Entry &) override {
        require(!current && index < manifest.entries.size());
        auto &root =
            *std::find_if(roots.rbegin(), roots.rend(), [&](const Root &r) { return r.base <= index; });
        auto local = index - root.base;
        root.files->open(local, root.files->manifest.entries.at(local));
        current = root.files.get();
    }
    void read(std::span<unsigned char> data) override {
        require(current);
        current->read(data);
    }
    void verify() override {
        require(current);
        std::exchange(current, nullptr)->verify();
    }
};
} // namespace ad::transfer
