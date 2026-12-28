#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QPointer>
#include <QtCore/QTemporaryDir>
#include <QtCore/QTimer>
#include <QtGui/QDragEnterEvent>
#include <QtGui/QDropEvent>
#include <QtGui/QGuiApplication>
#include <QtQml/QQmlApplicationEngine>
#include <QtQml/QQmlContext>
#include <QtQuick/QQuickItem>
#include <QtQuick/QQuickWindow>
#include <QtTest/QTest>
#include <cstdio>
#include "../agent/transfer_retry.hpp"
#include "../ui/qt/device_remarks.hpp"
#include "../ui/qt/file_draft.hpp"

// Exercises the embedded pure-QtQuick QML redesign without sending real credentials.
class TestBridge : public QObject {
    Q_OBJECT
  public:
    QString action, email, secret, copiedText, openedDir, lastCode;
    bool lastBool = false, lastRemember = false, lastKeep = false;
    int refreshes = 0, lastRate = 0;
    unsigned chosenCodec = 0, saveSequence = 0;
    bool softwareOnly = false;
    QString saveId;
    QStringList copied, submitted;
    QString remarksFile;

    Q_INVOKABLE QVariantMap readDeviceRemarks(const QString &owner) {
        return deviceRemarks::read(remarksFile, owner);
    }
    Q_INVOKABLE bool saveDeviceRemark(const QString &owner, const QString &id, const QString &value) {
        return deviceRemarks::save(remarksFile, owner, id, value);
    }

    Q_INVOKABLE void cancelVerification(QString user) {
        action = "cancel-verification";
        email = user;
    }
    Q_INVOKABLE void authenticate(QString op, QString user, QString value) {
        action = op;
        email = user;
        secret = value;
    }
    Q_INVOKABLE void upgradeDecision(QString id, QString nonce, bool yes) {
        action = (yes ? "adopt" : "cancel") + id + nonce;
    }
    Q_INVOKABLE void deviceAction(QString op, QString id, QString nonce) { action = op + id + nonce; }
    Q_INVOKABLE void copyText(QString text) {
        copiedText = text;
        action = "copy:" + text;
    }
    Q_INVOKABLE void rotateConnectCode(QString owner) { action = "rotate-code:" + owner; }
    Q_INVOKABLE void setAllowCodeConnect(QString owner, bool allow) {
        lastBool = allow;
        action = "allow-code:" + owner + ":" + (allow ? "1" : "0");
    }
    Q_INVOKABLE void connectByCode(QString owner, QString code, QString password, bool remember) {
        lastCode = code;
        secret = password;
        lastRemember = remember;
        action = "connect-code:" + owner + ":" + code + ":" + QString::number(password.size()) + ":" +
                 (remember ? "1" : "0");
    }
    Q_INVOKABLE void connectDevice(QString owner, QString peer, QString password, bool remember) {
        secret = password;
        lastRemember = remember;
        action = "connect-device:" + owner + ":" + peer + ":" + QString::number(password.size()) + ":" +
                 (remember ? "1" : "0");
    }
    Q_INVOKABLE void forgetSavedPassword(QString owner, QString peer) {
        action = "forget-pwd:" + owner + ":" + peer;
    }
    Q_INVOKABLE void requestLoginItem(QString owner, QString shown) {
        action = "startup:" + owner + ":" + shown;
    }
    Q_INVOKABLE void setAutoClipboard(QString owner, bool enabled) {
        lastBool = enabled;
        action = "auto-clip:" + owner + ":" + (enabled ? "1" : "0");
    }
    Q_INVOKABLE void toggleSessionClipboard(QString sid, QString peer, bool enabled) {
        lastBool = enabled;
        action = "session-clip:" + sid + ":" + peer + ":" + (enabled ? "1" : "0");
    }
    Q_INVOKABLE QString saveAccessPolicy(QString owner, QString value, bool required, bool keepExisting) {
        secret = value;
        lastBool = required;
        lastKeep = keepExisting;
        action = "policy:" + owner + ":" + QString::number(value.size()) + ":" + (required ? "1" : "0") +
                 ":" + (keepExisting ? "1" : "0");
        return saveId = "policy-" + QString::number(++saveSequence);
    }
    Q_INVOKABLE QString saveVideo(QString owner, int h, int fps, int mib, int limit, int mode, int codec,
                                  bool software) {
        chosenCodec = codec;
        softwareOnly = software;
        action = "video:" + owner + ":" + QString::number(h) + "/" + QString::number(fps) + "/" +
                 QString::number(mib) + "/" + QString::number(limit) + "/" + QString::number(mode);
        return saveId = "video-" + QString::number(++saveSequence);
    }
    Q_INVOKABLE QString chooseDownloadDir() { return "/tmp/custom-downloads"; }
    Q_INVOKABLE QString saveDownloadDir(QString owner, QString dir) {
        action = "download-dir:" + owner + ":" + dir;
        return saveId = "dir-" + QString::number(++saveSequence);
    }
    Q_INVOKABLE void openDirectory(QString path) {
        openedDir = path;
        action = "open-dir:" + path;
    }
    Q_INVOKABLE QString saveFileLimits(QString owner, int upload, int download, QString sid, QString job,
                                       QString peer, int rate) {
        action = "limits:" + owner + "/" + QString::number(upload) + "/" + QString::number(download) + "/" +
                 sid + "/" + job + "/" + peer + "/" + QString::number(rate);
        return saveId = "limit-" + QString::number(++saveSequence);
    }
    Q_INVOKABLE void viewAction(QString op, QString sid, QString peer) { action = op + sid + peer; }
    Q_INVOKABLE QStringList draftClipboard() { return copied; }
    Q_INVOKABLE QStringList draftDrop(const QList<QUrl> &urls) { return fileDraft(urls); }
    Q_INVOKABLE void sendDraft(QString owner, QString peer, int rate, QStringList files) {
        submitted = files;
        lastRate = rate;
        action = "draft:" + owner + ":" + peer + ":" + QString::number(files.size());
    }
    Q_INVOKABLE void sendFile(QString owner, QString peer, int rate, bool folder) {
        lastRate = rate;
        action = "send:" + owner + ":" + peer + ":" + (folder ? "dir" : "file");
    }
    Q_INVOKABLE void sendFileByCode(QString owner, QString code, int rate, bool folder) {
        lastRate = rate;
        action = "send-code:" + owner + ":" + code + ":" + (folder ? "dir" : "file");
    }
    Q_INVOKABLE void showHistory(QString owner, bool open) { action = owner + (open ? "open" : "close"); }
    Q_INVOKABLE void removeHistory(QString owner, QString id, bool clear) {
        action = owner + id + (clear ? "clear" : "remove");
    }
    Q_INVOKABLE void selectFile(QString peer) { action = "select-" + peer; }
    Q_INVOKABLE void pauseFile(QString id) { action = "pause" + id; }
    Q_INVOKABLE QStringList sourceFiles(bool folder) {
        return {folder ? "/tmp/source-dir" : "/tmp/source-file"};
    }
    Q_INVOKABLE void relinkFile(QString owner, QString peer, QString job, QString nonce, QStringList files) {
        action = owner + peer + job + nonce + files.join("|");
    }
    Q_INVOKABLE void resumeFile(QString job, bool discard) {
        action = (discard ? "discard" : "resume") + job;
    }
    Q_INVOKABLE void cancelFile(QString sid) { action = "cancel" + sid; }
    Q_INVOKABLE void refresh() { refreshes++; }
    Q_INVOKABLE void logout() { action = "logout"; }
};

static void check(bool condition, const char *what) {
    if (!condition)
        qFatal("Failed: %s", what);
}

int main(int argc, char **argv) {
    QGuiApplication app(argc, argv);
    QTemporaryDir scratch;
    check(scratch.isValid(), "private draft directory");
    auto filename = scratch.filePath("夹具🌙.bin");
    QFile file(filename);
    check(file.open(QIODevice::WriteOnly), "draft fixture");
    file.close();
    QMimeData clip;
    clip.setText(filename);
    check(fileDraft(&clip).isEmpty(), "plain text is never opened");
    auto url = QUrl::fromLocalFile(filename);
    auto folder = scratch.filePath("资料 100% # + 🌙");
    check(QDir().mkdir(folder), "private folder");
    auto folderUrl = QUrl::fromLocalFile(folder + "/");
    const QStringList selection{filename, folder};
    clip.setUrls({url, folderUrl});
    check(fileDraft(&clip) == selection && fileDraft(clip.urls()) == selection &&
              localFileDraft({filename, QDir::toNativeSeparators(folder + "/")}) == selection,
          "clipboard, drop and native picker agree on folder leaves");
    check(fileDraft({url, url}).isEmpty(), "duplicate file reference");
    check(fileDraft({folderUrl, QUrl::fromLocalFile(folder)}).isEmpty(), "duplicate directory hint");
    check(fileDraft({url, QUrl::fromLocalFile(filename + "/")}).isEmpty(), "false directory hint");
    check(fileDraft({QUrl::fromLocalFile(folder + "/../")}).isEmpty(), "never clean dot segments");
    check(localFileDraft({QDir::rootPath()}).isEmpty(), "reject system volume root");
    auto gone = scratch.filePath("removed");
    check(QDir().mkdir(gone) && !localFileDraft({gone}).isEmpty() && QDir().rmdir(gone) &&
              localFileDraft({filename, gone}).isEmpty(), "changed selection rejected as a batch");
#ifndef Q_OS_WIN
    auto alias = scratch.filePath("directory-link");
    check(QFile::link(folder, alias) && fileDraft({QUrl::fromLocalFile(alias + "/")}).isEmpty(),
          "directory hint cannot hide a symbolic link");
#endif
    check(fileDraft({QUrl("https://example.invalid/a")}).isEmpty(), "remote URL refused");
    check(fileDraft({QUrl::fromLocalFile("/")}).isEmpty(), "root refused");
    auto symlink = scratch.filePath("link");
#ifdef Q_OS_WIN
    symlink += ".lnk";
#endif
    check(QFile::link(filename, symlink) && fileDraft({QUrl::fromLocalFile(symlink)}).isEmpty(),
          "alias refused");

    TestBridge bridge;
    bridge.remarksFile = scratch.filePath("remarks.ini");
    bridge.copied = selection;
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("bridge", &bridge);
    engine.load(QUrl("qrc:/Main.qml"));
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
    check(window, "window");

    auto findItem = [&](const char *name) -> QQuickItem * {
        auto search = [&](auto &&self, QQuickItem *root) -> QQuickItem * {
            if (root->objectName() == name && root->isVisible())
                return root;
            for (auto child : root->childItems())
                if (auto found = self(self, child))
                    return found;
            return nullptr;
        };
        return search(search, window->contentItem());
    };
    auto item = [&](const char *name) {
        auto i = findItem(name);
        check(i && i->isVisible(), name);
        return i;
    };
    auto click = [&](const char *name) {
        auto i = item(name);
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                          i->mapToScene(i->boundingRect().center()).toPoint());
        QTest::qWait(50);
    };
    auto reply = [&](QVariantMap &model, const QString &channel, QString status, QString request = {},
                     QString owner = "local") {
        model[channel] = QVariantMap{{"request", request.isEmpty() ? bridge.saveId : request},
                                     {"owner", owner}, {"status", status}};
        window->setProperty("snapshot", model);
        QTest::qWait(70);
    };

    auto *dashboard = window->findChild<QQuickItem *>("dashboardLoader");
    check(dashboard && dashboard->property("source").toUrl() == QUrl("qrc:/Dashboard.qml"),
          "device dashboard is on-demand resource");
    window->show();
    check(!window->property("contentReady").toBool() && !dashboard->property("active").toBool(),
          "cold shell does not load dashboard");

    auto checkPrivateUi = [&](auto &&visit, QQuickItem *root) -> void {
        for (auto prop : {"text", "placeholderText", "label"}) {
            const auto text = root->property(prop).toString();
            check(!text.contains("127.0.0.1") && !text.contains("https://") && !text.contains("TURN/") &&
                  !text.contains("服务端") && !text.contains("服务器"), "no endpoint or route in visible UI");
        }
        for (auto child : root->childItems())
            if (child->isVisible()) visit(visit, child);
    };
    // 1. Auth & Upgrade flow
    window->setProperty("snapshot", QVariantMap{{"status", "login"}, {"devices", QVariantList{}},
                                                {"origin", "https://127.0.0.1:9443"},
                                                {"lab", true}, {"interactive", true},
                                                {"origin", "https://127.0.0.1:9443"}});
    QTest::qWait(80);
    check(window->property("contentReady").toBool() && !dashboard->property("active").toBool(),
          "login form loads without dashboard");
    checkPrivateUi(checkPrivateUi, window->contentItem());
    auto email = item("email"), secret = item("secret");
    email->setProperty("text", "fixture@example.invalid");
    secret->setProperty("text", "not-a-real-password");
    click("submit");
    check(bridge.action == "login" && secret->property("text").toString().isEmpty(), "login submits and clears");
    QVariantMap migration{{"lab", true}, {"interactive", true}, {"canUpgrade", true}, {"status", "login"},
                          {"origin", "https://127.0.0.1:9443"}, {"devices", QVariantList{}},
                          {"accountSequence", 10}};
    window->setProperty("snapshot", migration);
    QTest::qWait(70);
    click("chooseUpgrade");
    email->setProperty("text", "fixture@example.invalid");
    secret->setProperty("text", "user-provided");
    click("submit");
    check(bridge.action == "check-upgrade", "upgrade request");
    migration["status"] = "review-upgrade";
    migration["review"] = QVariantMap{{"device", "10101010-0000-4000-8000-000000000001"}, {"nonce", "n1"}};
    migration["accountSequence"] = 11;
    window->setProperty("snapshot", migration);
    QTest::qWait(70);
    check(item("cancelUpgrade")->hasActiveFocus(), "upgrade defaults to cancel");
    checkPrivateUi(checkPrivateUi, window->contentItem());
    click("confirmUpgrade");
    check(bridge.action == "adopt10101010-0000-4000-8000-000000000001n1", "upgrade confirm");

    // 2. Dashboard, 9-digit Connect Code & Errors
    QVariantList devices{
        QVariantMap{{"id", "local"}, {"name", "Work Mac"}, {"platform", "macos"}, {"online", true}, {"local", true}},
        QVariantMap{{"id", "spare"}, {"name", "Office PC"}, {"platform", "windows"}, {"online", true}, {"local", false}},
        QVariantMap{{"id", "phone"}, {"name", "Phone"}, {"platform", "android"}, {"online", false}, {"local", false}}
    };
    QVariantMap model{
        {"status", "online"},
        {"remarkScope", "first-account"},
        {"devices", devices},
        {"lab", true},
        {"interactive", true},
        {"canView", true},
        {"canTransfer", true},
        {"connectCode", "123456789"},
        {"loginItem", "off"},
        {"allowCodeConnect", true},
        {"autoClipboard", true},
        {"defaultDownloadDir", "/Users/test/Downloads/AnkiDesk"},
        {"savedPasswordPeers", QStringList{"spare"}},
        {"access", QVariantMap{{"configured", false}, {"required", false}}},
        {"video", QVariantMap{{"mode", 1}, {"height", 2160}, {"fps", 60}, {"codec", 0}, {"softwareOnly", false}}},
        {"resources", QVariantMap{{"mib", 1024}, {"limit", 0}, {"count", 0}, {"used", 20}, {"reserved", 40}}},
        {"fileLimits", QVariantMap{{"upload", 0}, {"download", 0}}}
    };
    window->setProperty("snapshot", model);
    QTest::qWait(80);
    check(!findItem("signInForm") && !findItem("promptPassword"), "no auth/password dialogs on dashboard");
    check(item("localConnectCode")->property("text").toString() == "123 456 789", "formatted 9-digit connect code");
    click("copyCode");
    check(bridge.copiedText == "123456789", "copy connect code");
    click("rotateCode");
    check(bridge.action == "rotate-code:local", "rotate connect code");
    click("allowCodeToggle");
    check(bridge.action == "allow-code:local:0", "disable connect code");
    check(!item("connectByCode")->isEnabled() && !item("sendByCode")->isEnabled(), "empty code disables actions");
    item("connectCodeInput")->setProperty("text", "987 654 321");
    QTest::qWait(40);
    check(item("connectByCode")->isEnabled() && item("sendByCode")->isEnabled(), "9-digit code enables actions");
    click("connectByCode");
    check(bridge.action == "connect-code:local:987 654 321:0:0", "connect by code");
    click("sendByCode");
    check(bridge.action == "send-code:local:987 654 321:file", "send file by code");

    for (const auto &[phase, expected] : std::vector<std::pair<QString, QString>>{
             {"busy", "远程会话中"},
             {"code-disabled", "关闭连接码"},
             {"not-found", "未找到"},
             {"permission-denied", "屏幕录制"}}) {
        model["desktop"] = QVariantMap{{"phase", phase}, {"sid", "err-" + phase}, {"peer", "spare"}};
        window->setProperty("snapshot", model);
        QTest::qWait(50);
        check(item("connectError")->property("text").toString().contains(expected), phase.toUtf8().constData());
    }
    model["desktop"] = QVariantMap{{"phase", "permission-denied"}, {"sid", "err-ax"}, {"peer", "spare"},
                                   {"permissionDeniedKind", "accessibility"}};
    window->setProperty("snapshot", model);
    QTest::qWait(50);
    check(item("connectError")->property("text").toString().contains("辅助功能"), "accessibility hint");
    model.remove("desktop");
    window->setProperty("snapshot", model);
    QTest::qWait(50);

    // 3. Search, Filter, One-click Connect & Direct Drag-Drop (zero modal)
    auto list = item("deviceList");
    check(list->property("count").toInt() == 3, "three devices");
    check(item("deviceSuffix-local")->property("text") == "6789", "local suffix matches home code");
    check(item("deviceSuffix-spare")->property("text") == "pare", "no code uses last four ID characters");
    check(findItem("editRemark-phone") && findItem("editRemark-local"), "local and offline devices are editable");
    auto sameName = model;
    sameName["devices"] = QVariantList{
        QVariantMap{{"id", "local"}, {"name", "AnkiDesk"}, {"platform", "macos"}, {"online", true}, {"local", true}},
        QVariantMap{{"id", "spare"}, {"name", "AnkiDesk"}, {"platform", "macos"}, {"online", true},
                    {"local", false}, {"codeSuffix", "0042"}}};
    window->setProperty("snapshot", sameName);
    QTest::qWait(60);
    check(item("deviceSuffix-spare")->property("text") == "0042", "same-name Mac keeps leading zeros");
    click("editRemark-spare");
    check(!findItem("closeDetails") && item("remarkInput")->hasActiveFocus(), "pencil only opens the remark field");
    item("remarkInput")->setProperty("text", "  书房 Mac  ");
    click("saveRemark");
    check(item("deviceName-spare")->property("text") == "书房 Mac" &&
              item("deviceName-local")->property("text") == "AnkiDesk", "remark belongs to one device ID");
    item("query")->setProperty("text", "书房");
    QTest::qWait(60);
    check(list->property("count").toInt() == 1 && findItem("details-spare"), "search by remark");
    item("query")->setProperty("text", "AnkiDesk");
    QTest::qWait(60);
    check(list->property("count").toInt() == 2, "search still includes original device name");
    item("query")->setProperty("text", "");
    QTest::qWait(60);
    click("editRemark-spare");
    item("remarkInput")->setProperty("text", "discard");
    click("cancelRemark");
    check(item("deviceName-spare")->property("text") == "书房 Mac", "cancel does not save");
    click("editRemark-spare");
    auto otherAccount = sameName;
    otherAccount["remarkScope"] = "second-account";
    window->setProperty("snapshot", otherAccount);
    QTest::qWait(60);
    check(!findItem("remarkInput") && item("deviceName-spare")->property("text") == "AnkiDesk",
          "switching accounts closes editor and hides previous remarks");
    window->setProperty("snapshot", sameName);
    QTest::qWait(60);
    check(item("deviceName-spare")->property("text") == "书房 Mac", "reload persisted device remark");
    item("query")->setProperty("text", "0042");
    QTest::qWait(60);
    check(list->property("count").toInt() == 1 && findItem("details-spare"), "search by code suffix");
    click("viewDevice");
    check(bridge.action == "connect-device:local:spare:0:0", "suffix is display-only; connect by original ID");
    click("editRemark-spare");
    check(item("remarkInput")->property("text") == "书房 Mac", "prefill previous remark");
    item("remarkInput")->setProperty("text", "   ");
    click("saveRemark");
    check(item("deviceName-spare")->property("text") == "AnkiDesk" &&
              bridge.readDeviceRemarks("first-account").isEmpty(), "blank restores original name");
    check(!bridge.saveDeviceRemark("first-account", "../other", "bad") &&
              !bridge.saveDeviceRemark("first-account", "spare", "two\nlines"), "reject invalid remarks");
    item("query")->setProperty("text", "");
    window->setProperty("snapshot", model);
    QTest::qWait(60);
    click("filterOnline");
    check(list->property("count").toInt() == 2, "online filter");
    click("filterOnline");
    item("query")->setProperty("text", "OFFICE");
    QTest::qWait(60);
    check(list->property("count").toInt() == 1, "search peer");
    click("viewDevice");
    check(bridge.action == "connect-device:local:spare:0:0", "one-click connect peer");

    auto drop = [&](QMimeData &mime, Qt::DropActions actions) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
        const auto pos = list->mapToScene(QPointF(60, 34));
#else
        const auto pos = list->mapToScene(QPointF(60, 34)).toPoint();
#endif
        QDragEnterEvent enter(pos, actions, &mime, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &enter);
        QDragMoveEvent move(pos, actions, &mime, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &move);
        if (!move.isAccepted()) {
            QDragLeaveEvent leave;
            QCoreApplication::sendEvent(window, &leave);
            return Qt::IgnoreAction;
        }
        QDropEvent event(pos, actions, &mime, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &event);
        QTest::qWait(60);
        return event.isAccepted() ? event.dropAction() : Qt::IgnoreAction;
    };
    check(drop(clip, Qt::MoveAction) == Qt::IgnoreAction, "reject move-only drop");
    QMimeData invalid;
    invalid.setUrls({url, QUrl::fromLocalFile(gone)});
    check(drop(invalid, Qt::CopyAction) == Qt::IgnoreAction && window->property("selectionError").toBool(),
          "invalid drop shows selectionError");
    bridge.submitted.clear();
    check(drop(clip, Qt::CopyAction | Qt::MoveAction) == Qt::CopyAction &&
              !window->property("selectionError").toBool() && bridge.submitted == selection &&
              bridge.action == "draft:local:spare:2",
          "valid drop sends directly without modal");

    // 4. DeviceDetails: forgetSavedPassword & 2-step revoke
    click("details-spare");
    check(window->property("detailId").toString() == "spare", "open device details");
    click("forgetSavedPassword");
    check(bridge.action == "forget-pwd:local:spare", "forget saved password in details");
    click("prepareRevoke");
    check(bridge.action == "prepare-revokespare", "prepare revoke");
    model["revoke"] = QVariantMap{{"peer", "spare"}, {"nonce", "rv1"}};
    window->setProperty("snapshot", model);
    QTest::qWait(60);
    check(item("closeDetails")->hasActiveFocus(), "revoke defaults to cancel");
    click("closeDetails");
    check(bridge.action == "cancel-revokesparerv1", "cancel revoke");
    click("details-spare");
    QTest::qWait(50);
    click("confirmRevoke");
    check(bridge.action == "confirm-revokesparerv1", "confirm revoke");
    model.remove("revoke");
    item("query")->setProperty("text", "");
    window->setProperty("snapshot", model);
    QTest::qWait(60);

    // 5. PasswordPrompt auto-open on password-required & savedPasswordCleared
    model["desktop"] = QVariantMap{{"phase", "password-required"}, {"sid", "pwd-1"}, {"peer", "spare"},
                                   {"peerName", "Office PC"}, {"savedPasswordCleared", true}};
    window->setProperty("snapshot", model);
    QTest::qWait(70);
    check(item("passwordHint")->property("text").toString().contains("已失效"), "stale password hint");
    check(!item("rememberPassword")->property("Accessible.checked").toBool(), "remember defaults unchecked");
    check(!item("submitPassword")->isEnabled(), "empty password disabled");
    item("promptPassword")->setProperty("text", "secret123");
    QTest::qWait(30);
    click("rememberPassword");
    click("submitPassword");
    check(bridge.action == "connect-device:local:spare:9:1" && bridge.secret == "secret123",
          "submit remembered password");
    check(!findItem("promptPassword"), "password prompt closes on submit");
    model["desktop"] = QVariantMap{{"phase", "password-required"}, {"sid", "pwd-2"}, {"connectCode", "555666777"}};
    window->setProperty("snapshot", model);
    QTest::qWait(70);
    item("promptPassword")->setProperty("text", "abcdef");
    click("submitPassword");
    check(bridge.action == "connect-code:local:555666777:6:0", "code password submit");

    // 6. SettingsPanel — all 3 tabs
    window->resize(720, 480);
    QTest::qWait(60);
    click("openSettings");
    check(window->property("settingsOpen").toBool() && item("closeSettings")->hasActiveFocus(),
          "settings opens with close focus");
    // Tab 0: Security (min 6 chars + savedPasswordList)
    click("requirePasswordToggle");
    check(!item("saveAccess")->isEnabled(), "require pwd with empty draft disabled");
    item("hostPasswordInput")->setProperty("text", "12345");
    QTest::qWait(30);
    check(!item("saveAccess")->isEnabled(), "5-char password rejected");
    item("hostPasswordInput")->setProperty("text", "123456");
    QTest::qWait(30);
    check(item("saveAccess")->isEnabled(), "6-char password accepted");
    click("saveAccess");
    check(bridge.action == "policy:local:6:1:0", "save 6-char access policy");
    auto savedAccess = [&](bool configured, bool required) {
        model["access"] = QVariantMap{{"saveRequest", bridge.saveId}, {"saveStatus", "saved"},
                                      {"configured", configured}, {"required", required}};
        window->setProperty("snapshot", model);
        QTest::qWait(60);
    };
    savedAccess(true, true);
    check(item("hostPasswordInput")->property("text").toString().isEmpty(), "password cleared on commit");
    check(item("savedPasswordList")->property("count").toInt() == 1, "saved password peer row");
    click("requirePasswordToggle");
    click("saveAccess");
    check(bridge.action == "policy:local:0:0:1", "turning verification off preserves the password");
    check(!item("requirePasswordToggle")->isEnabled(), "freeze password controls until receipt");
    savedAccess(true, false);
    click("clearHostPassword");
    click("requirePasswordToggle");
    click("saveAccess");
    check(bridge.action == "policy:local:0:1:1", "turning verification back on cancels pending clear");
    savedAccess(true, true);
    click("requirePasswordToggle");
    click("clearHostPassword");
    click("saveAccess");
    check(bridge.action == "policy:local:0:0:0", "only explicit clear removes the password");
    savedAccess(false, false);
    check(!findItem("clearHostPassword"), "hide clear after confirmed deletion");
    // Tab 1: Video & Performance + Auto Clipboard
    click("tabVideo");
    click("modeCustom");
    item("memoryLimit")->setProperty("text", "249");
    check(!item("saveVideo")->isEnabled(), "reject memory underflow");
    item("memoryLimit")->setProperty("text", "2048");
    item("viewLimit")->setProperty("text", "4");
    click("softwareOnly");
    check(!item("codec1")->isEnabled() && !item("codec2")->isEnabled(), "software mode disables HW codecs");
    click("codec4");
    click("autoClipboardToggle");
    check(bridge.action == "auto-clip:local:0", "toggle auto clipboard");
    click("saveVideo");
    const auto firstVideo = bridge.saveId;
    check(!item("saveVideo")->isEnabled(), "freeze saveVideo pending receipt");
    reply(model, "videoSave", "saved", {}, "other");
    check(!item("saveVideo")->isEnabled(), "ignore wrong owner receipt");
    reply(model, "videoSave", "save-failed");
    check(item("videoSaveError")->property("text").toString().contains("未能保存") &&
              item("saveVideo")->isEnabled(), "failed video save shows error");
    click("saveVideo");
    reply(model, "videoSave", "saved", firstVideo);
    check(!item("saveVideo")->isEnabled(), "ignore stale video save receipt");
    reply(model, "videoSave", "saved");
    check(bridge.action == "video:local:2160/60/2048/4/0" && bridge.chosenCodec == 4 && bridge.softwareOnly,
          "video save committed");
    // Tab 2: Files & System
    click("tabFiles");
    auto startup = item("loginItemToggle");
    check(bridge.action == "startup:local:refresh" && startup->isEnabled(), "read system login setting on entry");
    click("loginItemToggle");
    check(bridge.action == "startup:local:off" && !startup->property("filled").toBool(), "request consent, no optimistic enable");
    auto loginState = [&](QString value, bool pending, bool blocked) {
        model["loginItem"] = value;
        model["loginItemPending"] = pending;
        model["loginItemBlocked"] = blocked;
        window->setProperty("snapshot", model);
        QTest::qWait(40);
    };
    loginState("off", true, false);
    check(!startup->isEnabled(), "no duplicate requests during consent");
    loginState("on", false, true);
    check(!startup->isEnabled() && startup->property("filled").toBool(), "startup blocked during sharing");
    loginState("not-installed", false, false);
    check(!startup->isEnabled(), "portable installs cannot register");
    loginState("on", false, false);
    click("loginItemToggle");
    check(bridge.action == "startup:local:on", "request disabling an enabled login item");
    loginState("approval", false, false);
    check(item("loginItemApproval")->isVisible(), "show approval shortcut button when approval needed");
    click("loginItemToggle");
    check(bridge.action == "startup:local:approval", "request approval guidance from toggle");
    model["serviceMode"] = true;
    loginState("on", false, true);
    check(!startup->isEnabled() && startup->property("filled").toBool(), "service mode locks login item on");
    model.remove("serviceMode");
    loginState("on", false, false);
    checkPrivateUi(checkPrivateUi, window->contentItem());
    check(item("downloadDirLabel")->property("text").toString() == "/Users/test/Downloads/AnkiDesk",
          "default download dir shown");
    click("chooseDownloadDir");
    check(bridge.action == "download-dir:local:/tmp/custom-downloads", "choose download dir saves");
    click("openDownloadDir");
    check(bridge.openedDir == "/tmp/custom-downloads", "open download dir");
    click("resetDownloadDir");
    check(bridge.action == "download-dir:local:", "reset download dir");
    item("uploadLimit")->setProperty("text", "19");
    check(!item("saveLimits")->isEnabled(), "reject upload below 20 KiB/s");
    item("uploadLimit")->setProperty("text", "1024");
    item("downloadLimit")->setProperty("text", "2048");
    click("saveLimits");
    reply(model, "limitSave", "save-failed");
    check(item("limitsSaveError")->property("text").toString().contains("未能保存"), "limit save failure");
    click("saveLimits");
    reply(model, "limitSave", "saved");
    check(bridge.action == "limits:local/1048576/2097152////0", "save file limits");
    click("closeSettings");
    check(!window->property("settingsOpen").toBool(), "close settings");

    // 7. Active session bar, Hosting top stop, Auto-clipboard toggle, VideoDetails
    window->resize(880, 600);
    QTest::qWait(60);
    QVariantMap session{
        {"phase", "active"}, {"host", false}, {"sid", "s-live"}, {"peer", "spare"},
        {"peerName", "Office PC"}, {"qualityMode", 2}, {"requestedCodec", 2}, {"selectedCodec", 1},
        {"clipboard", QVariantMap{{"autoSync", true}}},
        {"metrics", QVariantMap{{"width", 3840}, {"height", 2160}, {"fps10", 298}, {"kbps", 12880},
                                {"rtt", 27}, {"jitterMs", 14}, {"codecUs", 3111}, {"lossPermille", 12},
                                {"engine", "VideoToolbox"}, {"codec", "H264"}}}
    };
    model["desktop"] = session;
    model["desktops"] = QVariantList{session};
    window->setProperty("snapshot", model);
    QTest::qWait(80);
    click("toggleSessionClip");
    check(bridge.action == "session-clip:s-live:spare:0", "session auto clipboard toggle");
    click("streamStats");
    check(item("videoDetails")->property("text").toString().contains("2160p") &&
              item("videoDetails")->property("text").toString().contains("27ms") &&
              item("codecDetails")->property("text").toString().contains("HEVC 不可用") &&
              item("qualityDetails")->property("text").toString().contains("画质优先"),
          "video details modal");
    click("hideVideoDetails");
    session["host"] = true;
    model["desktop"] = session;
    model["desktops"] = QVariantList{session};
    window->setProperty("snapshot", model);
    QTest::qWait(70);
    model["hostTransfers"] = "another-session";
    window->setProperty("snapshot", model);
    QTest::qWait(40);
    check(!window->property("hostTransferOpen").toBool(), "ignore stale transfer request");
    model["hostTransfers"] = "s-live";
    window->setProperty("snapshot", model);
    QTest::qWait(50);
    check(window->property("hostTransferOpen").toBool(), "show transfer panel for the active host");
    click("hostSendFile");
    check(bridge.action == "send:local:spare:file", "host transfer targets current peer");
    click("closeHostTransfers");
    model.remove("hostTransfers");
    window->setProperty("snapshot", model);
    QTest::qWait(50);
    check(!window->property("hostTransferOpen").toBool(), "transfer panel closes");
    click("stopHostTop");
    check(bridge.action == "end-views-livespare", "top red stop host button");
    click("endView");
    check(bridge.action == "end-views-livespare", "session bar stop button");
    model.remove("desktop");
    model.remove("desktops");
    window->setProperty("snapshot", model);
    QTest::qWait(50);

    // 8. Transfer bar, openLocation, TransferHistory & RelinkSource
    for (const auto &[phase, label] : std::vector<std::pair<QString, QString>>{
             {ad::fileEndStatus(1, false, false), "传输失败"},
             {ad::fileEndStatus(2, true, false), "已拒绝"},
             {ad::fileEndStatus(5, true, false), "验证失败"},
             {ad::fileEndStatus(6, true, false), "对方传输槽位忙"},
             {ad::fileEndStatus(7, true, false), "对方已关闭连接码接入"}}) {
        model["transfer"] = QVariantMap{{"phase", phase}, {"sender", true}, {"route", 3},
                                        {"peer", "spare"}, {"sid", "ended"}, {"bytes", 0}};
        window->setProperty("snapshot", model);
        QTest::qWait(50);
        check(!window->property("transferActive").toBool() &&
                  item("transferStatus")->property("text").toString().startsWith(label),
              "distinct terminal file status");
    }
    model["transfer"] = QVariantMap{{"phase", "complete"}, {"sender", false}, {"peer", "spare"},
                                    {"name", "report.pdf"}, {"total", 4096}, {"bytes", 4096},
                                    {"directory", "/Users/test/Downloads/AnkiDesk"}};
    window->setProperty("snapshot", model);
    QTest::qWait(60);
    click("openLocation");
    check(bridge.openedDir == "/Users/test/Downloads/AnkiDesk", "open received file location");

    model["transfer"] = QVariantMap{{"phase", "paused"}, {"sender", true}, {"peer", "spare"},
                                    {"job", "job1"}, {"sourceNonce", "sn1"}, {"roots", 2},
                                    {"bytes", 512}, {"total", 1024}};
    window->setProperty("snapshot", model);
    QTest::qWait(60);
    click("fileHistory");
    check(item("closeHistory")->hasActiveFocus() && bridge.action == "localopen", "open history");
    model["fileHistory"] = QVariantList{QVariantMap{{"name", "batch.txt"}, {"total", 789}, {"count", 1},
                                                    {"id", "h1"}, {"at", 1797084000000LL},
                                                    {"phase", "complete"}, {"sender", true}, {"peer", "spare"}}};
    window->setProperty("snapshot", model);
    QTest::qWait(60);
    check(item("historyList")->property("count").toInt() == 1, "history list item");
    click("clearHistory");
    click("clearHistory");
    check(bridge.action == "localh1clear", "confirmed clear history");
    click("closeHistory");
    check(bridge.action == "localclose", "close history");

    click("relinkSource");
    check(item("dismissSource")->hasActiveFocus(), "relink defaults to cancel");
    click("sourceFolders");
    click("sourceFiles");
    click("checkSource");
    check(bridge.action == "localsparejob1sn1/tmp/source-dir|/tmp/source-file", "relink ordered roots");
    click("resumeFile");
    check(bridge.action == "resumejob1", "resume transfer");

    click("refresh");
    check(bridge.refreshes == 1, "refresh button");
    click("logout");
    check(bridge.action == "logout", "sign out");
    puts("PASS embedded pure-QtQuick UI: auth, upgrade, 9-digit connect code, errors, direct drop, "
         "DeviceDetails, PasswordPrompt, SettingsPanel (3 tabs), session bar, VideoDetails, "
         "transfer openLocation, history, relinkSource, logout");
}
#include "quick_flow.moc"
