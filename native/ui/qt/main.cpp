#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QTimer>
#include <QtCore/QElapsedTimer>
#include <atomic>
#include <QtCore/QUuid>
#include <QtGui/QGuiApplication>
#include <QtGui/QClipboard>
#include "device_remarks.hpp"
#include "file_draft.hpp"
#include "../desktop_theme.hpp"
#include <QtQml/QQmlApplicationEngine>
#include <QtQml/QQmlContext>
#include <QtQuick/QQuickWindow>
#include <cstdio>
#include <utility>
#ifdef Q_OS_WIN
#include "../frame_windows.hpp"
#else
#include <QtCore/QSocketNotifier>
#include <fcntl.h>
#include <unistd.h>
#endif

QStringList chooseTransferPaths(bool folder, bool receiving, bool relink = false, bool inbox = false);
QStringList chooseSendPaths();
QString chooseDownloadDirectory();
void openLocalDirectory(const QString &path);
// The child never receives account tokens, session credentials or device keys.
// Only a local user selection supplies a path, never the device list or offer.
class Bridge final : public QObject {
    Q_OBJECT
    QByteArray input;
    QJsonObject model;
    struct List {
        const char *key, *count;
        int max;
        QJsonArray rows;
    };
    List lists[5] = {{"devices", "deviceCount", 16384, {}},
                     {"desktops", "desktopCount", 16384, {}},
                     {"fileHistory", "historyCount", 32, {}},
                     {"inboxGrants", "inboxCount", 32, {}},
                     {"transfers", "transferCount", 5, {}}};
    int page = 0;
    QQuickWindow *window = nullptr;
#ifdef Q_OS_WIN
    QTimer timer;
    ad::fluent::Frame *windowFrame = nullptr;
#endif
    int serial = 0, count = 0, lastSerial = 0;
    // Render callbacks may be on another thread. A queued swap for a prior
    // model must never acknowledge the current one, including restored windows.
    std::atomic<int> submitted{0}, synchronizedModel{0};
    QElapsedTimer clock;
    qint64 guiReady = 0, qmlReady = 0, received = 0, applied = 0;
    bool traceStartup = false;
    static void send(const QJsonObject &obj) {
        auto bytes = QJsonDocument(obj).toJson(QJsonDocument::Compact);
        bytes.append('\n');
        bool failed = fwrite(bytes.data(), 1, bytes.size(), stdout) != size_t(bytes.size()) || fflush(stdout);
        bytes.fill(0);
        if (failed)
            QCoreApplication::quit();
    }
    void poll() {
        // One credited page fits in one read. Keep the partial-read path for
        // stream sockets and large device lists.
        char bytes[32768];
#ifdef Q_OS_WIN
        DWORD n = 0, avail = 0;
        auto pipe = GetStdHandle(STD_INPUT_HANDLE);
        if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &avail, nullptr))
            return QCoreApplication::quit();
        if (!avail)
            return;
        if (!ReadFile(pipe, bytes, qMin<DWORD>(sizeof(bytes), avail), &n, nullptr))
            return QCoreApplication::quit();
#else
        auto n = ::read(STDIN_FILENO, bytes, sizeof(bytes));
        if (n < 0 && (errno == EINTR || errno == EAGAIN))
            return;
#endif
        if (n <= 0 || input.size() + n > 131072)
            return QCoreApplication::quit();
        input.append(bytes, n);
        std::fill_n(bytes, n, 0);
        if (!input.endsWith('\n')) {
            if (input.size() >= 131072)
                return QCoreApplication::quit();
#ifdef Q_OS_WIN
            timer.start(3);
#endif
            return;
        }
        auto message = QJsonDocument::fromJson(input).object();
        input.fill(0);
        input.clear();
        const auto id = message.value("serial").toInt();
        if (message.value("v").toInt() != 1 || id <= 0 || !message.value("devices").isArray())
            return QCoreApplication::quit();
        if (!page) {
            if (serial || id <= lastSerial || message.value("op").toString() != "snapshot")
                return QCoreApplication::quit();
            model = message;
            if (!lastSerial) {
                received = clock.elapsed();
                traceStartup = message.value("lab").toBool();
            }
        } else if (message.value("op").toString() != "device-page" || model.value("serial").toInt() != id ||
                   message.value("index").toInt() != page)
            return QCoreApplication::quit();
        const bool fragmented = page || message.value("moreDevices").toBool();
        bool more = false, added = false;
        for (auto &list : lists) {
            bool present = message.contains(list.key);
            if (message.value(list.count) != model.value(list.count) ||
                (fragmented && present != model.contains(list.count)) ||
                (!present && model.contains(list.count)))
                return QCoreApplication::quit();
            if (!present)
                continue;
            if (!message.value(list.key).isArray())
                return QCoreApplication::quit();
            auto part = message.value(list.key).toArray();
            added |= !part.isEmpty();
            if (!page)
                list.rows = part;
            else
                for (auto row : part)
                    list.rows.append(row);
            int expected =
                model.contains(list.count) ? model.value(list.count).toInt(-1) : int(list.rows.size());
            if (expected < list.rows.size() || expected > list.max)
                return QCoreApplication::quit();
            more |= expected > list.rows.size();
        }
        if ((page && !added) || message.value("moreDevices").toBool() != more)
            return QCoreApplication::quit();
        if (more) {
#ifdef Q_OS_WIN
            timer.start(3);
#endif
            send({{"v", 1}, {"op", "device-next"}, {"serial", id}, {"index", ++page}});
            return;
        }
        // Publish atomically: no partial account view, empty selection, or
        // temporary disappearance of an outstanding local consent dialog.
        model.remove("moreDevices");
        const int total = int(lists[0].rows.size());
        for (auto &list : lists) {
            if (model.contains(list.key))
                model[list.key] = list.rows;
            list.rows = {};
        }
        page = 0;
        message = std::exchange(model, QJsonObject{});
        serial = id;
        count = total;
#ifdef Q_OS_WIN
        timer.start(40);
#endif
        if (!window->setProperty("snapshot", message.toVariantMap()) ||
            !window->property("contentReady").toBool())
            return QCoreApplication::exit(2);
        applied = clock.elapsed();
        submitted.store(id);
        if (message.value("focus").toBool() || !window->isVisible()) {
            const bool wasVisible = window->isVisible();
            if (window->visibility() == QWindow::Minimized)
                window->showNormal();
            else
                window->show();
            window->raise();
            window->requestActivate();
#ifdef Q_OS_WIN
            if (!wasVisible && windowFrame)
                windowFrame->syncFrame();
#endif
        }
        // An occluded window may not swap until it becomes visible again.
        // Acknowledge the applied model separately; only an actual swap can
        // count as first paint. Never acknowledge a newer snapshot by mistake.
        if (serial > 1) {
            const int expected = serial;
            QTimer::singleShot(750, this, [this, expected] {
                if (serial == expected)
                    acknowledge("applied");
            });
        }
        window->update();
    }
    void acknowledge(const char *op) {
        if (!serial)
            return;
        if (traceStartup && !lastSerial) {
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
            std::fprintf(stderr, "qt-runtime %s %s %s\n",
#ifdef Q_PROCESSOR_ARM_64
                         "arm64",
#else
                         "x64",
#endif
                         qVersion(),
                         window->rendererInterface()->graphicsApi() == QSGRendererInterface::Software
                             ? "software"
                             : "rhi");
#endif
            std::fprintf(stderr, "qt-start %lld %lld %lld %lld %lld\n", (long long)guiReady,
                         (long long)qmlReady, (long long)received, (long long)applied,
                         (long long)clock.elapsed());
            std::fflush(stderr);
        }
        send({{"v", 1}, {"op", op}, {"serial", serial}, {"count", count}});
        submitted.store(0);
        lastSerial = serial;
        serial = 0;
    }

  public:
#ifdef Q_OS_WIN
    void setFrame(ad::fluent::Frame *frame) { windowFrame = frame; }
#endif
    Q_INVOKABLE QString readTheme() {
        return QString::fromStdString(ad::theme::readMode());
    }
    Q_INVOKABLE bool saveTheme(const QString &mode) {
        const auto m = mode.toStdString();
        if (m != "dark" && m != "light" && m != "system")
            return false;
        const bool ok = ad::theme::saveMode(m);
#ifdef Q_OS_WIN
        if (windowFrame)
            windowFrame->refreshTheme();
#endif
        return ok;
    }
    Q_INVOKABLE QVariantMap readDeviceRemarks(const QString &owner) {
        return deviceRemarks::read(deviceRemarks::file(), owner);
    }
    Q_INVOKABLE bool saveDeviceRemark(const QString &owner, const QString &id, const QString &value) {
        if (!window || !window->isActive())
            return false;
        const auto snapshot = window->property("snapshot").toMap();
        if (snapshot.value("remarkScope") != owner || snapshot.value("status") != "online")
            return false;
        for (const auto &row : snapshot.value("devices").toList()) {
            if (row.toMap().value("id") == id)
                return deviceRemarks::save(deviceRemarks::file(), owner, id, value);
        }
        return false;
    }
    Q_INVOKABLE void cancelVerification(const QString &email) {
        send({{"v", 1}, {"op", "cancel-verification"}, {"email", email}});
    }
    Q_INVOKABLE void authenticate(const QString &action, const QString &email, const QString &secret) {
        if (action != "login" && action != "verify" && action != "register" && action != "check-upgrade")
            return;
        send({{"v", 1}, {"op", action}, {"email", email.trimmed()}, {"secret", secret}});
    }
    Q_INVOKABLE void upgradeDecision(const QString &device, const QString &nonce, bool approve) {
        if (device.size() == 36 && nonce.size() == 36)
            send({{"v", 1}, {"op", "upgrade-decision"}, {"device", device}, {"nonce", nonce},
                  {"approve", approve && window && window->isActive()}});
    }
    Q_INVOKABLE void deviceAction(const QString &action, const QString &id, const QString &nonce) {
        if (action == "prepare-revoke" || action == "confirm-revoke" || action == "cancel-revoke")
            send({{"v", 1}, {"op", action}, {"peer", id}, {"nonce", nonce}});
    }
    Q_INVOKABLE void logout() { send({{"v", 1}, {"op", "logout"}}); }
    Q_INVOKABLE void proxyTest(const QString &mode, const QString &host, int port, const QString &username,
                               const QString &password, bool keepSavedPassword) {
        send({{"v", 1},
              {"op", "proxy-test"},
              {"mode", mode},
              {"host", host.trimmed()},
              {"port", port},
              {"username", username},
              {"password", password},
              {"keepSavedPassword", keepSavedPassword}});
    }
    Q_INVOKABLE void proxySave(const QString &mode, const QString &host, int port, const QString &username,
                               const QString &password, bool keepSavedPassword) {
        send({{"v", 1},
              {"op", "proxy-save"},
              {"mode", mode},
              {"host", host.trimmed()},
              {"port", port},
              {"username", username},
              {"password", password},
              {"keepSavedPassword", keepSavedPassword}});
    }
    Q_INVOKABLE void proxyRetry() { send({{"v", 1}, {"op", "proxy-retry"}}); }
    Q_INVOKABLE void captchaChallenge() { send({{"v", 1}, {"op", "captcha-challenge"}}); }
    Q_INVOKABLE void captchaVerify(const QString &id, int x, int durationMs, const QVariantList &trail) {
        QJsonArray arr;
        for (const auto &pt : trail) {
            const auto row = pt.toList();
            if (row.size() == 3)
                arr.append(QJsonArray{row[0].toInt(), row[1].toInt(), row[2].toInt()});
        }
        send({{"v", 1},
              {"op", "captcha-verify"},
              {"challenge_id", id},
              {"x", x},
              {"duration_ms", durationMs},
              {"trail", arr}});
    }
    Q_INVOKABLE void captchaDismiss() { send({{"v", 1}, {"op", "captcha-dismiss"}}); }
    Q_INVOKABLE void backgroundRate(QString sid, QString peer, int fps) {
        if (fps == 5 || fps == 10 || fps == 15 || fps == 30)
            send({{"v", 1}, {"op", "background-fps"}, {"sid", sid}, {"peer", peer}, {"fps", fps}});
    }
    Q_INVOKABLE void clipboardAction(QString op, QString sid, QString peer, int id) {
        if (op == "clipboard-send" || op == "clipboard-accept" || op == "clipboard-decline")
            send({{"v", 1}, {"op", op}, {"sid", sid}, {"peer", peer}, {"id", id}});
    }
    Q_INVOKABLE void decideTakeover(QString sid, QString request, QString decision, QString peer,
                                    QString target, bool relinquish) {
        if (!relinquish || window->isActive())
            send({{"v", 1},
                  {"op", "takeover-decision"},
                  {"sid", sid},
                  {"request", request},
                  {"decision", decision},
                  {"peer", peer},
                  {"target", target},
                  {"relinquish", relinquish}});
    }
    Q_INVOKABLE QString saveVideo(QString owner, int height, int fps, int mib, int limit, int mode, int codec,
                                  bool softwareOnly) {
        const auto request = window->isActive() ? QUuid::createUuid().toString(QUuid::WithoutBraces) : QString{};
        if (!request.isEmpty())
            send({{"v", 1},
                  {"op", "set-video"},
                  {"request", request},
                  {"codec", codec},
                  {"softwareOnly", softwareOnly},
                  {"mode", mode},
                  {"owner", owner},
                  {"height", height},
                  {"fps", fps},
                  {"mib", mib},
                  {"limit", limit}});
        return request;
    }
    Q_INVOKABLE QString saveAccess(QString owner, QString value, bool clear, bool required, bool inputAllowed,
                                bool remember) {
        const auto request = window->isActive() ? QUuid::createUuid().toString(QUuid::WithoutBraces) : QString{};
        if (!request.isEmpty())
            send({{"v", 1},
                  {"op", "set-access"},
                  {"confirm", true},
                  {"request", request},
                  {"owner", owner},
                  {"accessValue", value},
                  {"clear", clear},
                  {"required", required},
                  {"input", inputAllowed},
                  {"remember", remember}});
        value.fill(QChar(0));
        return request;
    }
    Q_INVOKABLE QString rotateCode(QString owner) {
        if (!window->isActive())
            return {};
        auto request = QUuid::createUuid().toString(QUuid::WithoutBraces);
        send({{"v", 1}, {"op", "rotate-code"}, {"owner", owner}, {"request", request}});
        return request;
    }
    Q_INVOKABLE void clearCode(QString owner) {
        if (window->isActive())
            send({{"v", 1}, {"op", "clear-code"}, {"owner", owner}});
    }
    Q_INVOKABLE void passwordConnect(QString owner, QString peer, QString value, bool temporary,
                                     bool takeover, int displays) {
        if (window->isActive() && displays >= 1 && displays <= 3) {
            QJsonObject request{{"v", 1},
                                {"op", takeover ? "request-takeover" : "view"},
                                {"owner", owner},
                                {"peer", peer},
                                {"accessValue", value},
                                {"temporary", temporary}};
            if (displays > 1)
                request["displays"] = displays;
            send(request);
        }
        value.fill(QChar(0));
    }
    Q_INVOKABLE void rememberView(QString sid, QString peer, bool control) {
        if (window->isActive())
            send({{"v", 1},
                  {"op", control ? "allow-control" : "allow-view"},
                  {"sid", sid},
                  {"peer", peer},
                  {"remember", true}});
    }
    Q_INVOKABLE void forgetTrust(QString owner, QString peer, bool all) {
        if (window->isActive())
            send({{"v", 1},
                  {"op", all ? "forget-all-trust" : "forget-trust"},
                  {"owner", owner},
                  {"peer", peer}});
    }
    Q_INVOKABLE void displayConnect(const QString &owner, const QString &peer, int count, bool takeover) {
        if (window->isActive() && (count == 2 || count == 3))
            send({{"v", 1},
                  {"op", takeover ? "request-takeover" : "view"},
                  {"owner", owner},
                  {"peer", peer},
                  {"displays", count}});
    }
    Q_INVOKABLE void viewAction(const QString &op, const QString &session, const QString &peer) {
        if (op == "select-view" || op == "view" || op == "request-takeover" || op == "allow-view" ||
            op == "allow-control" || op == "deny-view" || op == "end-view")
            send({{"v", 1}, {"op", op}, {"sid", session}, {"peer", peer}});
    }
    Q_INVOKABLE void showHistory(QString owner, bool open) {
        if (!open || window->isActive())
            send({{"v", 1}, {"op", "show-history"}, {"owner", owner}, {"open", open}});
    }
    Q_INVOKABLE void removeHistory(QString owner, QString id, bool clear) {
        if (window->isActive())
            send({{"v", 1},
                  {"op", clear ? "clear-history" : "remove-history"},
                  {"owner", owner},
                  {"id", id},
                  {"confirmed", clear}});
    }
    Q_INVOKABLE QString saveFileLimits(const QString &owner, int upload, int download, const QString &sid,
                                       const QString &job, const QString &peer, int rate) {
        if (!window->isActive())
            return {};
        const auto request = QUuid::createUuid().toString(QUuid::WithoutBraces);
        send({{"v", 1},
              {"op", "set-file-limits"},
              {"request", request},
              {"owner", owner},
              {"upload", upload},
              {"download", download},
              {"sid", sid},
              {"job", job},
              {"peer", peer},
              {"rate", rate}});
        return request;
    }
    Q_INVOKABLE void selectFile(const QString &peer) {
        send({{"v", 1}, {"op", "select-file"}, {"peer", peer}});
    }
    Q_INVOKABLE QStringList draftClipboard() {
        if (!window->isActive())
            return {};
        return fileDraft(QGuiApplication::clipboard()->mimeData());
    }
    Q_INVOKABLE QStringList draftDrop(const QList<QUrl> &urls) { return fileDraft(urls); }
    Q_INVOKABLE void copyText(const QString &text) {
        if (!text.isEmpty())
            QGuiApplication::clipboard()->setText(text);
    }
    Q_INVOKABLE void rotateConnectCode(const QString &owner) {
        if (window->isActive() && !owner.isEmpty())
            send({{"v", 1}, {"op", "rotate-connect-code"}, {"owner", owner}});
    }
    Q_INVOKABLE void setAllowCodeConnect(const QString &owner, bool allow) {
        if (window->isActive() && !owner.isEmpty())
            send({{"v", 1}, {"op", "set-allow-code-connect"}, {"owner", owner}, {"allow", allow}});
    }
    Q_INVOKABLE void connectByCode(const QString &owner, const QString &code, QString password = {},
                                   bool remember = false) {
        if (window->isActive() && !owner.isEmpty() && !code.trimmed().isEmpty()) {
            QJsonObject req{{"v", 1}, {"op", "view"}, {"owner", owner}, {"connectCode", code.trimmed()}};
            if (!password.isEmpty()) {
                req["accessValue"] = password;
                req["rememberPassword"] = remember;
            }
            send(req);
        }
        password.fill(QChar(0));
    }
    Q_INVOKABLE void connectDevice(const QString &owner, const QString &peer, QString password = {},
                                   bool remember = false) {
        if (window->isActive() && !owner.isEmpty() && !peer.isEmpty()) {
            QJsonObject req{{"v", 1}, {"op", "view"}, {"owner", owner}, {"peer", peer}};
            if (!password.isEmpty()) {
                req["accessValue"] = password;
                req["rememberPassword"] = remember;
            }
            send(req);
        }
        password.fill(QChar(0));
    }
    Q_INVOKABLE void forgetSavedPassword(const QString &owner, const QString &peer) {
        if (window->isActive() && !owner.isEmpty() && !peer.isEmpty())
            send({{"v", 1}, {"op", "forget-saved-password"}, {"owner", owner}, {"peer", peer}});
    }
    Q_INVOKABLE void setAutoClipboard(const QString &owner, bool enabled) {
        if (window->isActive() && !owner.isEmpty())
            send({{"v", 1}, {"op", "set-auto-clipboard"}, {"owner", owner}, {"enabled", enabled}});
    }
    Q_INVOKABLE void requestLoginItem(const QString &owner, const QString &shown) {
        if (window->isActive() && !owner.isEmpty())
            send({{"v", 1}, {"op", "login-item-dialog"}, {"owner", owner}, {"shown", shown}});
    }
    Q_INVOKABLE void requestServiceAction(const QString &owner, const QString &action) {
        if (window->isActive() && (action == "refresh" || action == "install" || action == "uninstall" ||
                                   action == "update"))
            send({{"v", 1}, {"op", "service-action"}, {"owner", owner}, {"action", action}});
    }
    Q_INVOKABLE void toggleSessionClipboard(const QString &sid, const QString &peer, bool enabled) {
        if (!sid.isEmpty())
            send({{"v", 1}, {"op", "clipboard-auto"}, {"sid", sid}, {"peer", peer}, {"enabled", enabled}});
    }
    Q_INVOKABLE QString saveAccessPolicy(QString owner, QString value, bool required, bool keepExisting) {
        const auto request = window->isActive() ? QUuid::createUuid().toString(QUuid::WithoutBraces) : QString{};
        if (!request.isEmpty())
            send({{"v", 1},
                  {"op", "set-access"},
                  {"confirm", true},
                  {"request", request},
                  {"owner", owner},
                  {"accessValue", value},
                  {"required", required},
                  {"keepExisting", keepExisting}});
        value.fill(QChar(0));
        return request;
    }
    Q_INVOKABLE QString chooseDownloadDir() {
        if (!window->isActive())
            return {};
        return chooseDownloadDirectory();
    }
    Q_INVOKABLE QString saveDownloadDir(const QString &owner, const QString &directory) {
        if (!window->isActive() || owner.isEmpty())
            return {};
        const auto request = QUuid::createUuid().toString(QUuid::WithoutBraces);
        send({{"v", 1},
              {"op", "set-download-dir"},
              {"request", request},
              {"owner", owner},
              {"directory", directory}});
        return request;
    }
    Q_INVOKABLE void openDirectory(const QString &path) {
        if (window->isActive() && !path.isEmpty())
            openLocalDirectory(path);
    }
    Q_INVOKABLE void sendFileByCode(QString owner, QString code, int rate, bool folder) {
        if (!window->isActive() || owner.isEmpty() || code.trimmed().isEmpty())
            return;
#ifdef Q_OS_MACOS
        auto paths = folder ? chooseTransferPaths(true, false) : chooseSendPaths();
#else
        auto paths = chooseTransferPaths(folder, false);
#endif
        if (paths.isEmpty())
            return;
        auto clean = localFileDraft(paths);
        if (clean.isEmpty()) {
            window->setProperty("selectionError", true);
            return;
        }
        auto first = clean.takeFirst();
        QJsonObject command{{"v", 1},
                            {"op", "send-file"},
                            {"connectCode", code.trimmed()},
                            {"path", first},
                            {"rate", rate},
                            {"additional", QJsonArray::fromStringList(clean)},
                            {"paste", false},
                            {"owner", owner}};
        if (QJsonDocument(command).toJson(QJsonDocument::Compact).size() > 12000) {
            window->setProperty("selectionError", true);
            return;
        }
        window->setProperty("selectionError", false);
        send(command);
    }
    Q_INVOKABLE void sendFile(QString owner, QString peer, int rate, bool folder) {
        if (window->isActive() && !owner.isEmpty()) {
            const auto session = window->property("hostTransferSession").toString();
#ifdef Q_OS_MACOS
            auto paths = folder ? chooseTransferPaths(true, false) : chooseSendPaths();
#else
            auto paths = chooseTransferPaths(folder, false);
#endif
            sendSelection(owner, peer, rate, std::move(paths), false, session);
        }
    }
    Q_INVOKABLE void sendDraft(QString owner, QString peer, int rate, QStringList paths) {
        if (window->isActive() && !owner.isEmpty())
            sendSelection(owner, peer, rate, std::move(paths), false);
    }
    Q_INVOKABLE void confirmPath(QString sid, QString job, QString peer, QString nonce) {
        if (window->isActive())
            send({{"v", 1},
                  {"op", "confirm-path"},
                  {"sid", sid},
                  {"job", job},
                  {"peer", peer},
                  {"nonce", nonce}});
    }

  private:
    void sendSelection(QString owner, QString peer, int rate, QStringList paths, bool paste,
                       const QString &hostSession = {}) {
        if (paths.isEmpty())
            return;
        auto clean = localFileDraft(paths);
        if (clean.isEmpty()) {
            window->setProperty("selectionError", true);
            return;
        }
        auto first = clean.takeFirst();
        QJsonObject command{{"v", 1},       {"op", "send-file"},
                            {"peer", peer}, {"path", first},
                            {"rate", rate}, {"additional", QJsonArray::fromStringList(clean)},
                            {"paste", paste}, {"owner", owner}};
        if (!hostSession.isEmpty())
            command["hostSession"] = hostSession;
        if (QJsonDocument(command).toJson(QJsonDocument::Compact).size() > 12000) {
            window->setProperty("selectionError", true);
            return;
        }
        window->setProperty("selectionError", false);
        send(command);
    }

  public:
    Q_INVOKABLE QString chooseInbox() {
        if (!window->isActive())
            return {};
        const auto paths = chooseTransferPaths(true, true, false, true);
        if (paths.size() != 1 || paths.front().toUtf8().size() >= 4096)
            return {};
        return paths.front();
    }
    Q_INVOKABLE void approveInbox(QString owner, QString peer, QString session, QString job, QString nonce,
                                  QString path, int gib) {
        if (!window->isActive() || path.isEmpty() || path.toUtf8().size() >= 4096 || gib < 1 || gib > 1000000)
            return;
        QJsonObject message{{"v", 1},         {"op", "accept-file"}, {"sid", session},
                            {"job", job},     {"owner", owner},      {"peer", peer},
                            {"nonce", nonce}, {"directory", path},   {"confirmed", true},
                            {"inboxGiB", gib}};
        if (QJsonDocument(message).toJson(QJsonDocument::Compact).size() < 12000)
            send(message);
    }
    Q_INVOKABLE void revokeInbox(QString owner, QString peer, QString revision) {
        if (window->isActive())
            send({{"v", 1},
                  {"op", "revoke-inbox"},
                  {"owner", owner},
                  {"peer", peer},
                  {"revision", revision},
                  {"confirmed", true}});
    }
    Q_INVOKABLE void decideFile(QString session, QString job, bool approve) {
        if (approve) {
            const auto dirs = chooseTransferPaths(true, true);
            if (dirs.size() == 1)
                send({{"v", 1},
                      {"op", "accept-file"},
                      {"sid", session},
                      {"job", job},
                      {"directory", dirs.front()}});
        } else
            send({{"v", 1}, {"op", "decline-file"}, {"sid", session}, {"job", job}});
    }
    Q_INVOKABLE void pauseFile(const QString &session) {
        send({{"v", 1}, {"op", "pause-file"}, {"sid", session}});
    }
    Q_INVOKABLE QStringList sourceFiles(bool folder) {
        if (!window->isActive())
            return {};
        return localFileDraft(chooseTransferPaths(folder, false, true));
    }
    Q_INVOKABLE void relinkFile(QString owner, QString peer, QString job, QString request,
                                QStringList files) {
        if (!window->isActive() || files.isEmpty() || files.size() > 64)
            return;
        auto clean = localFileDraft(files);
        if (clean.isEmpty()) {
            window->setProperty("selectionError", true);
            return;
        }
        const auto path = clean.takeFirst();
        QJsonObject message{{"v", 1},         {"op", "relink-file"},
                            {"owner", owner}, {"peer", peer},
                            {"job", job},     {"request", request},
                            {"path", path},   {"additional", QJsonArray::fromStringList(clean)}};
        if (QJsonDocument(message).toJson(QJsonDocument::Compact).size() > 12000) {
            window->setProperty("selectionError", true);
            return;
        }
        window->setProperty("selectionError", false);
        send(message);
    }
    Q_INVOKABLE void resumeFile(const QString &job, bool discard) {
        send({{"v", 1}, {"op", discard ? "discard-file" : "resume-file"}, {"job", job}});
    }
    Q_INVOKABLE void cancelFile(const QString &session) {
        send({{"v", 1}, {"op", "cancel-file"}, {"sid", session}});
    }
    Q_INVOKABLE void refresh() { send({{"v", 1}, {"op", "refresh"}}); }
    void start(QQuickWindow *root, QElapsedTimer started, qint64 gui) {
        clock = started;
        guiReady = gui;
        qmlReady = clock.elapsed();
        window = root;
        connect(
            window, &QQuickWindow::beforeSynchronizing, this,
            [this] { synchronizedModel.store(submitted.load()); }, Qt::DirectConnection);
        connect(
            window, &QQuickWindow::frameSwapped, this,
            [this] {
                const auto swapped = synchronizedModel.exchange(0);
                if (swapped)
                    QMetaObject::invokeMethod(
                        this,
                        [this, swapped] {
                            if (serial == swapped)
                                acknowledge("frame");
                        },
                        Qt::QueuedConnection);
            },
            Qt::DirectConnection);
#ifdef Q_OS_WIN
        connect(&timer, &QTimer::timeout, this, &Bridge::poll);
        timer.start(5);
        QTimer::singleShot(0, this, [this] { poll(); });
#else
        // The agent writes one credited page to an inherited socket. Once
        // registered, both the first buffered page and later fragments wake
        // the GUI loop directly. No periodic wakeups while the model is idle.
        const int flags = fcntl(STDIN_FILENO, F_GETFL);
        if (flags < 0 || fcntl(STDIN_FILENO, F_SETFL, flags | O_NONBLOCK) < 0) {
            QTimer::singleShot(0, this, [] { QCoreApplication::exit(2); });
            return;
        }
        auto *inbox = new QSocketNotifier(STDIN_FILENO, QSocketNotifier::Read, this);
        connect(inbox, &QSocketNotifier::activated, this, &Bridge::poll);
#endif
    }
};
int main(int argc, char **argv) {
    QElapsedTimer started;
    started.start();
#if defined(Q_OS_MACOS) || (defined(Q_OS_WIN) && defined(Q_PROCESSOR_ARM_64))
    // The 2D manager needs no GPU scene graph. Keep video rendering in the
    // dedicated Viewer process (Metal on Mac, D3D11 on Windows).
    QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
#endif
    QGuiApplication app(argc, argv);
    auto gui = started.elapsed();
    app.setApplicationName("AnkiDesk");
    Bridge bridge;
    QQmlApplicationEngine engine;
    engine.rootContext()->setContextProperty("bridge", &bridge);
    engine.load(QUrl("qrc:/Main.qml"));
    auto root = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
    if (!root)
        return 2;
#ifdef Q_OS_WIN
    ad::fluent::Frame frame;
    if (app.platformName() == "windows" && !frame.attach(reinterpret_cast<HWND>(root->winId())))
        return 2;
    bridge.setFrame(&frame);
#endif
    bridge.start(root, started, gui);
    return app.exec();
}
#include "ui.moc"
