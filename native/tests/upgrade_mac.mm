// Compile separately. Supplied app paths are only ever used as read sources;
// all mutations take place in a newly created private test folder.
#define AD_TEST_OFFLINE_INSTALLER 1
#include "../../scripts/macos/upgrade.mm"
#include <iostream>
#include <fstream>
using namespace offline;
void reject(const char *name, auto action) {
    try {
        action();
    } catch (const std::exception &) {
        std::cout << "PASS " << name << std::endl;
        return;
    }
    throw std::runtime_error(name);
}
static void verifyWorkers(const fs::path &app) {
    for (NSString *worker in @[@"AnkiDeskHost", @"AnkiDeskViewer"]) {
        auto task = [NSTask new];
        auto io = [NSPipe pipe];
        task.executableURL = [[url(app) URLByAppendingPathComponent:@"Contents/MacOS"] URLByAppendingPathComponent:worker];
        task.arguments = @[@"--worker-info"];
        task.standardOutput = io;
        task.standardInput = NSFileHandle.fileHandleWithNullDevice;
        require([task launchAndReturnError:nullptr]);
        [task waitUntilExit];
        auto output = [[NSString alloc] initWithData:io.fileHandleForReading.readDataToEndOfFile encoding:NSUTF8StringEncoding];
        require(!task.terminationStatus && [output isEqualToString:@"direct-capture-unattended\n"]);
    }
}
static void exercise(const fs::path &previous, const fs::path &candidate, const fs::path &root,
                     bool profiles) {
    // Test-only barrier. Python independently inventories this specific live
    // copy, then exercises the matching lab Agent in a separate profile.
    auto checkpoint = [&](const char *stage) {
        if (profiles) {
            std::cout << "PROFILE " << stage << " " << root.filename().string() << std::endl;
            std::string reply;
            require(std::getline(std::cin, reply) && reply == stage);
        }
    };
    const auto live = root / appName, backup = root / backupName;
    const auto older = root / "AnkiDesk Community Preview.rollback";
    fs::create_directory(older);
    std::ofstream(older / "older-copy") << "retain";
    require(inspect(previous).version == Version::previous && inspect(candidate).version == Version::current);
    require([NSFileManager.defaultManager copyItemAtURL:url(previous) toURL:url(live) error:nullptr]);
    Directory folder(root);
    const auto original = review(root);
    require(original.action == Action::upgrade && original.rollback.version == Version::absent);
    checkpoint("initial");
    unsigned checks = 0;
    auto idle = [&] { ++checks; };
    auto success = [] {};
    reject("other update in progress", [&] { Directory concurrent(root); });
    ensureIdle(live);
    auto pipe = [NSPipe pipe];
    auto task = [NSTask new];
    task.executableURL = [url(live) URLByAppendingPathComponent:@"Contents/MacOS/AnkiDeskTransfer"];
    task.standardInput = pipe;
    task.standardOutput = NSFileHandle.fileHandleWithNullDevice;
    task.standardError = NSFileHandle.fileHandleWithNullDevice;
    require([task launchAndReturnError:nullptr]);
    @try {
        usleep(120000);
        require(task.running);
        reject("live transfer worker prevents replacement", [&] { apply(candidate, folder, original, [] {}, success); });
        require(task.running && review(root) == original);
    } @finally {
        [pipe.fileHandleForWriting closeFile];
        if (task.running)
            [task terminate];
        [task waitUntilExit];
    }
    ensureIdle(live);
    reject("running app refused", [&] {
        apply(candidate, folder, original, [] { throw std::runtime_error("busy"); }, success);
    });
    require(review(root) == original);
    fs::create_directory_symlink(live, backup);
    reject("symlink backup refused", [&] { review(root); });
    require(fs::is_symlink(backup));
    fs::remove(backup);
    auto link = live / "Contents/Frameworks/QtCore.framework/Versions/Current";
    auto target = fs::read_symlink(link);
    fs::remove(link);
    fs::create_symlink("../../unexpected", link);
    reject("escaping framework link refused", [&] { review(root); });
    fs::remove(link);
    fs::create_symlink(target, link);
    auto icon = live / "Contents/Resources/AnkiDesk.icns";
    fs::create_hard_link(icon, root / "hardlink");
    reject("extra hardlink refused", [&] { review(root); });
    fs::remove(root / "hardlink");
    const auto note = live / "user-note";
    std::ofstream(note) << "retain";
    reject("unexpected file preserved", [&] { apply(candidate, folder, original, idle, success); });
    require(fs::file_size(note) == 6);
    fs::remove(note);
    require(review(root) == original && checks == 0);
    reject("interruption before swap", [&] {
        apply(candidate, folder, original, [&] {
            if (++checks == 2)
                throw std::runtime_error("interrupted");
        }, success);
    });
    const auto prepared = review(root);
    require(checks == 2 && prepared.live == original.live && prepared.rollback.version == Version::current);
    reject("stale confirmation refused", [&] { apply(candidate, folder, original, idle, success); });
    reject("fault-after-swap", [&] {
        apply(candidate, folder, prepared, idle, [] { throw std::runtime_error("postcondition"); });
    });
    require(checks == 4 && review(root) == prepared);
    std::cout << "PASS original restored after post-swap failure" << std::endl;
    checkpoint("restored");
    apply(candidate, folder, prepared, idle, success);
    auto upgraded = review(root);
    require(upgraded.action == Action::rollback && upgraded.live == prepared.rollback && upgraded.rollback == original.live);
    verifyWorkers(live);
    std::cout << "PASS verified upgrade and retained backup, both media entry points" << std::endl;
    checkpoint("upgraded");
    const auto minimum = minimumSystem(backup);
    require(runnable(minimum, minimum));
    require(!runnable({14, 0, 0}, {14, 0, 1}) && runnable({14, 1, 0}, {14, 0, 1}));
    reject("incompatible OS rollback refused", [&] {
        apply(candidate, folder, upgraded, idle, success, {minimum.majorVersion - 1, 0, 0});
    });
    require(review(root) == upgraded);
    auto file = backup / "Contents/Info.plist";
    auto bytes = fs::file_size(file);
    std::ofstream(file, std::ios::app) << '!';
    reject("backup modified after consent", [&] { apply(candidate, folder, upgraded, idle, success); });
    require(inspect(live) == upgraded.live);
    fs::resize_file(file, bytes);
    apply(candidate, folder, upgraded, idle, success);
    require(review(root) == prepared);
    verifyWorkers(live);
    std::cout << "PASS verified rollback, both media entry points" << std::endl;
    checkpoint("rolled-back");
    apply(candidate, folder, review(root), idle, success);
    require(review(root) == upgraded);
    std::cout << "PASS confirmed repeat upgrade" << std::endl;
    checkpoint("upgraded-again");
    if (profiles) {
        apply(candidate, folder, upgraded, idle, success);
        require(review(root) == prepared);
        checkpoint("revoked-rollback");
        apply(candidate, folder, prepared, idle, success);
        require(review(root) == upgraded);
        checkpoint("signed-out-upgrade");
    }
    std::string value;
    std::ifstream(older / "older-copy") >> value;
    require(value == "retain");
    std::cout << "PASS earlier rollback slot preserved" << std::endl;
}
int main(int argc, char **argv) {
    @autoreleasepool {
        try {
            const bool profiles = argc == 4 && std::string_view(argv[3]) == "--profile-checkpoints";
            require((argc == 3 || profiles) && getenv("TMPDIR") && getenv("ANKIDESK_WORK_DIR"));
            fs::path tmp = fs::canonical(getenv("TMPDIR"));
            require(tmp == fs::canonical(getenv("ANKIDESK_WORK_DIR")) / "tmp");
            std::string name = (tmp / "upgrade-rehearsal-XXXXXX").string();
            require(mkdtemp(name.data()));
            try {
                exercise(argv[1], argv[2], name, profiles);
            } catch (...) {
                fs::remove_all(name);
                throw;
            }
            fs::remove_all(name);
            return 0;
        } catch (const std::exception &e) {
            std::cerr << "FAIL isolated upgrade: " << e.what() << std::endl;
            return 1;
        }
    }
}
