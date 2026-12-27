#pragma once
#include "../transfer/receive.hpp"
#include <filesystem>
#include <fstream>
namespace t = ad::transfer;
namespace fs = std::filesystem;
// Private fixture: only fixed names under a fresh directory. Never join a
// peer-supplied path to the destination, even if its digest was approved.
struct FixtureSink : t::Sink {
    fs::path root = "received", folder = root / "Lab", stage, final;
    std::ofstream stream;
    static t::Sha256 read(const fs::path &p) {
        t::require(!fs::is_symlink(p) && fs::is_regular_file(p) && fs::hard_link_count(p) == 1);
        std::ifstream file(p, std::ios::binary);
        t::require(file.good());
        std::array<unsigned char, 65536> b{};
        t::Sha256 hash;
        while (file.read((char *)b.data(), b.size()) || file.gcount())
            hash.add(t::View(b).first(file.gcount()));
        t::require(file.eof() && !file.bad());
        return hash;
    }
    fs::path partial(size_t i) const { return root / (".ankidesk-abc123-" + std::to_string(i) + ".partial"); }
    t::Checkpoint prepare(const t::Manifest &m) override {
        t::require(m.entries.size() == 3 && m.entries[0].directory && m.entries[0].name == u"Lab" &&
                   !m.entries[1].directory && m.entries[1].name == u"数据-🌙.bin" &&
                   !m.entries[2].directory && m.entries[2].name == u"empty" && m.entries[2].size == 0);
        t::require(fs::is_directory(root) && !fs::is_symlink(root));
        t::Checkpoint point;
        if (fs::exists("fixture.receipt")) {
            t::require(fs::is_directory(folder) && !fs::is_symlink(folder));
            point.index = 1;
            point.prefix = read(partial(1));
            point.offset = fs::file_size(partial(1));
        }
        auto free = fs::space(root).available;
        t::require(point.offset <= m.total && free >= (2ull << 30) &&
                   free - (2ull << 30) >= m.total - point.offset);
        return point;
    }
    void directory(size_t index, const t::Entry &) override {
        t::require(!index);
        if (!fs::create_directory(folder)) {
            folder = root / "Lab (1)";
            t::require(fs::create_directory(folder));
        }
    }
    void open(size_t i, const t::Entry &e, uint64_t offset) override {
        t::require((i == 1 || i == 2) && e.parent == 0 && !fs::is_symlink(folder));
        stage = partial(i);
        final = folder / (i == 1 ? fs::path(u"数据-🌙.bin") : fs::path("empty"));
        t::require(!fs::is_symlink(stage) &&
                   (!fs::exists(stage) ? !offset
                                       : (fs::is_regular_file(stage) && fs::hard_link_count(stage) == 1 &&
                                          fs::file_size(stage) == offset)));
        stream.open(stage, std::ios::binary | std::ios::app);
        t::require(stream.good());
    }
    void write(t::View v) override {
        stream.write((const char *)v.data(), v.size());
        t::require(stream.good());
    }
    void publish(const t::Digest &expected) override {
        stream.close();
        t::require(!stream.fail() && read(stage).value() == expected);
        fs::create_hard_link(stage, final);
        t::require(fs::remove(stage));
    }
};
