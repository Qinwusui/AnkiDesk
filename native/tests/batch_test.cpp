#ifdef _WIN32
#include "../transfer/disk_windows.hpp"
#else
#include "../transfer/disk_mac.hpp"
#include <filesystem>
#endif
#include "../transfer/selection.hpp"
#include <cassert>
#include <fstream>
#include <iostream>
#include <cstdlib>
namespace fs = std::filesystem;
namespace t = ad::transfer;
static void check(bool ok) {
    if (!ok)
        throw std::runtime_error("batch test failed");
}
static void rejects(auto body) {
    try {
        body();
    } catch (const t::Interrupted &) {
        return;
    }
    throw std::runtime_error("accepted invalid receipt");
}
int main() {
    check(sodium_init() >= 0);
    auto work = fs::current_path();
    check(work.filename().string().starts_with("batch-test-") && fs::is_empty(work));
    t::BatchKey key, wrong;
    randombytes_buf(key.bytes.data(), 32);
    randombytes_buf(wrong.bytes.data(), 32);
    auto input = work / "fixtures", out = work / "out";
    fs::create_directories(input / "nested");
    fs::create_directories(out / "fixtures");
    std::ofstream(input / "a.txt") << "abc";
    std::ofstream(input / "nested" / "b.txt") << "def";
    auto path = [](const fs::path &p) {
        auto bytes = p.u8string();
        return std::string(bytes.begin(), bytes.end());
    };
    // A directory move preserves all object identities. A different nested
    // file with the same leaf name, size and timestamp must not. Verify the
    // original wire manifest remains identical in both cases.
    {
        const auto moved = work / "moved";
        fs::create_directory(moved);
        t::Selection first(path(input), {});
        const auto id = first.sourceId();
        const auto wireHash = first.manifest.hash.value();
        fs::rename(input, moved / "fixtures");
        const auto tree = moved / "fixtures";
        t::Selection same(path(tree), {});
        check(same.sourceId() == id && same.manifest.hash.value() == wireHash);
        const auto folder = tree / "nested", leaf = folder / "b.txt", saved = work / "prior";
        auto ftime = fs::last_write_time(leaf), dtime = fs::last_write_time(folder);
        fs::rename(leaf, saved);
        std::ofstream(leaf) << "deX";
        fs::last_write_time(leaf, ftime);
        fs::last_write_time(folder, dtime);
        t::Selection replaced(path(tree), {});
        check(replaced.sourceId() != id && replaced.manifest.hash.value() == wireHash);
        rejects([&] { same.open(3, same.manifest.entries.at(3)); });
        t::Bytes bytes(3);
        rejects([&] { same.read(bytes); });
        fs::remove(leaf);
        fs::rename(saved, leaf);
        fs::last_write_time(folder, dtime);
        // Put the original leaf under a different directory with the same
        // name and modification time. Reject the changed ancestor as well.
        auto parentTime = fs::last_write_time(tree);
        fs::rename(folder, work / "saved-parent");
        fs::create_directory(folder);
        fs::rename(work / "saved-parent" / "b.txt", leaf);
        fs::last_write_time(folder, dtime);
        fs::last_write_time(tree, parentTime);
        rejects([&] { same.open(3, same.manifest.entries.at(3)); });
        fs::rename(leaf, work / "saved-parent" / "b.txt");
        fs::remove(folder);
        fs::rename(work / "saved-parent", folder);
        fs::last_write_time(folder, dtime);
        fs::last_write_time(tree, parentTime);
        same.open(3, same.manifest.entries.at(3));
        same.read(bytes);
        same.verify();
        check(bytes == t::Bytes({'d','e','f'}));
        t::Selection returned(path(tree), {});
        check(returned.sourceId() == id && returned.manifest.hash.value() == wireHash);
        fs::rename(tree, input);
    }
    t::DiskSource src(path(input));
    auto &manifest = src.manifest;
    check(manifest.entries.size() == 4);
    t::Approval offer{u"job", u"fixtures", 4, 6, t::hex(manifest.hash.value())};
    t::Bytes first{'a', 'b', 'c'}, last{'d', 'e', 'f'};
    auto create = [&](const t::BatchKey &master) {
        return t::DiskSink(path(out), "local", "peer", offer, master);
    };
    {
        auto sink = create(key);
        auto cp = sink.prepare(manifest);
        check(!cp.index && !cp.offset);
        sink.directory(0, manifest.entries[0]);
        sink.open(1, manifest.entries[1], 0);
        sink.write(first);
        sink.publish(t::digest(first));
        sink.directory(2, manifest.entries[2]);
        sink.open(3, manifest.entries[3], 0);
        sink.write(t::View(last).first(2));
    }
    auto root = out / "fixtures (1)";
    auto prior = root / "a.txt";
    auto nested = root / "nested";
    auto receipt = out / "absent";
    for (auto &item : fs::directory_iterator(out))
        if (item.path().filename().string().starts_with(".ankidesk-"))
            receipt = item.path() / "receipt-v1";
    check(fs::file_size(receipt) == t::Receipts::recordSize * 3 && fs::file_size(prior) == 3);
    rejects([&] {
        auto sink = create(wrong);
        sink.prepare(manifest);
    });
    std::ofstream(prior) << "bad";
    rejects([&] {
        auto sink = create(key);
        sink.prepare(manifest);
    });
    std::ofstream(prior) << "abc";
    fs::rename(nested, root / "original");
    fs::create_directory(nested);
    rejects([&] {
        auto sink = create(key);
        sink.prepare(manifest);
    });
    fs::remove(nested);
    fs::rename(root / "original", nested);
    auto flip = [&] {
        std::fstream f(receipt, std::ios::binary | std::ios::in | std::ios::out);
        f.seekg(37);
        auto ch = f.get();
        check(ch != EOF);
        f.seekp(37);
        f.put(char(ch ^ 1));
        check(bool(f));
    };
    flip();
    rejects([&] {
        auto sink = create(key);
        sink.prepare(manifest);
    });
    flip();
    {
        auto sink = create(key);
        auto cp = sink.prepare(manifest);
        check(cp.index == 3 && cp.offset == 2 && cp.prefix.value() == t::digest(t::View(last).first(2)));
        sink.open(cp.index, manifest.entries[3], cp.offset);
        sink.write(t::View(last).last(1));
        sink.publish(t::digest(last));
        sink.complete();
    }
    check(fs::is_empty(out / "fixtures") && fs::file_size(nested / "b.txt") == 3 &&
          !fs::exists(receipt.parent_path()));
    std::cout << "PASS folder receipt: resume, collision, wrong key, modified file, replaced directory, "
                 "tampered record"
              << std::endl;
}
