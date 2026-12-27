#include "../transfer/disk_mac.hpp"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iostream>
namespace fs = std::filesystem;
namespace t = ad::transfer;
static void rejects(auto f) {
    try {
        f();
        assert(false);
    } catch (const t::Interrupted &) {
    }
}
int main() {
    assert(sodium_init() >= 0);
    t::requireStorageSpace(t::storageReserve, 0);
    t::requireStorageSpace(t::storageReserve + 1, 1);
    for (const auto &[free, pending] : {std::pair<uint64_t, uint64_t>{t::storageReserve - 1, 0},
                                        {t::storageReserve, 1}, {UINT64_MAX, UINT64_MAX}}) {
        try {
            t::requireStorageSpace(free, pending);
            assert(false && "disk reserve was not enforced");
        } catch (const t::InsufficientSpace &) {
        }
    }
    char temp[] = "disk-test-XXXXXX";
    assert(mkdtemp(temp));
    auto root = fs::canonical(temp);
    fs::create_directories(root / "input" / "empty");
    fs::create_directory(root / "out");
    assert(t::inboxLocation("/Users/owner/Downloads/专用目录"));
    assert(t::inboxLocation(R"(D:\docs\incoming)"));
    for (auto path : {"/", "/usr/local/bin", "/Users/a/Library/LaunchAgents", "/Users/a/hidden/.ssh", "C:/",
                      "C:/Users/a/AppData/hidden", "C:/Users/a/StArTUp", "C:/Windows/System32"})
        assert(!t::inboxLocation(path));
    auto src = root / "input" / "资料.bin";
    std::ofstream(src) << "abc";
    fs::create_symlink(src, root / "input" / "link");
    rejects([&] { t::DiskSource input((root / "input").string()); });
    fs::remove(root / "input" / "link");
    t::DiskSource file(src.string());
    auto m = file.manifest;
    t::Approval a{u"job", u"name", 1, 3, t::hex(m.hash.value())};
    t::BatchKey master;
    randombytes_buf(master.bytes.data(), 32);
    t::Bytes abc{'a', 'b', 'c'};
    std::string original;
    {
        t::DiskSink s((root / "out").string(), "local", "peer", a, master);
        original = s.folderIdentity();
        s.requireEmptyInbox();
        fs::create_directory(root / "out" / "input");
        rejects([&] { s.requireEmptyInbox(); });
        assert(!s.hasPartial() && !s.prepare(m).offset);
        s.open(0, m.entries.front(), 0);
        s.write(t::View(abc).first(2));
    }
    {
        t::DiskSink s((root / "out").string(), "local", "peer", a, master);
        assert(s.folderIdentity() == original && s.hasPartial());
        auto cp = s.prepare(m);
        assert(cp.offset == 2 && cp.prefix.value() == t::digest(t::View(abc).first(2)));
        s.open(0, m.entries.front(), 2);
        s.write(t::View(abc).last(1));
        s.publish(t::digest(abc));
        s.complete();
    }
    assert(fs::file_size(root / "out" / "资料.bin") == 3);
    fs::rename(root / "out", root / "actual");
    fs::create_directory(root / "out");
    {
        t::DiskSink replacement((root / "out").string(), "local", "peer", a, master);
        assert(replacement.folderIdentity() != original && !replacement.hasPartial());
    }
    assert(fs::is_empty(root / "out"));
    fs::remove(root / "out");
    fs::rename(root / "actual", root / "out");
    t::DiskSource source((root / "input").string());
    auto &batch = source.manifest;
    assert(batch.entries.size() == 3);
    t::DiskSink disk((root / "out").string(), "local", "peer", a, master);
    disk.prepare(batch);
    for (size_t i = 0; i < batch.entries.size(); i++) {
        auto &e = batch.entries[i];
        if (e.directory) {
            disk.directory(i, e);
            continue;
        }
        source.open(i, e);
        t::Bytes data(e.size);
        source.read(data);
        source.verify();
        assert(data == abc);
        disk.open(i, e, 0);
        disk.write(data);
        disk.publish(t::digest(data));
    }
    disk.complete();
    assert(fs::is_empty(root / "out" / "input") && fs::is_directory(root / "out" / "input (1)" / "empty"));
    assert(fs::file_size(root / "out" / "input (1)" / "资料.bin") == 3);
    std::ofstream(src) << "changed";
    rejects([&] { file.open(0, m.entries.front()); });
    fs::create_directory_symlink(root / "out", root / "alias");
    rejects([&] { t::Fd::directory((root / "alias").string()); });
    fs::remove_all(root);
    std::cout
        << "PASS descriptor-relative files, restart prefix, changed source, unsafe link and collision\n";
}
