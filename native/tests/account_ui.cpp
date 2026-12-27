// A separate test executable built with the actual application entry and
// Bridge. Only QTest events sent to this process's offscreen QQuickWindow.
#include <QtTest/QTest>
#include <QtQuick/QQuickItem>
#include <QtCore/QFile>
#include <QtCore/QSaveFile>
#include <QtCore/QRegularExpression>
#include <QtCore/QDir>
#define main nativeQtMain
#include "../ui/qt/main.cpp"
#undef main

static QQuickItem *visible(QQuickItem *parent, const char *name) {
    if (parent->objectName() == name && parent->isVisible())
        return parent;
    for (auto *child : parent->childItems())
        if (auto *found = visible(child, name))
            return found;
    return nullptr;
}
static QByteArray inputFile(const char *name) {
    QFile f(name);
    if (!f.exists())
        return {};
    if (f.symLinkTarget().size() || !f.open(QIODevice::ReadOnly) || f.size() > 512)
        qFatal("invalid fixture input");
    auto content = f.readAll();
    f.close();
    if (!f.remove())
        qFatal("could not retire input");
    return content;
}
static void mark(const char *step) {
    QSaveFile result("ui-step");
    if (!result.open(QIODevice::WriteOnly) || result.write(step) < 0 || !result.commit())
        qFatal("no fixture progress");
}
static bool labOrigin(const QString &origin) {
    static const auto expected = QString::fromUtf8(inputFile("ui-origin"));
    const QUrl url(origin);
    return origin == expected && url.scheme() == "https" && url.port() > 1023 &&
           (url.host() == "127.0.0.1" || url.host().startsWith("192.0.2.")) && url.userInfo().isEmpty() &&
           url.path().isEmpty();
}
static void exercise() {
    auto *timer = new QTimer(qApp);
    QObject::connect(timer, &QTimer::timeout, timer, [timer] {
        static int last = 0, steps = 0;
        if (++steps > 1500)
            qFatal("account flow timeout");
        if (QGuiApplication::platformName() != "offscreen")
            qFatal("not an isolated window");
        for (auto *window : QGuiApplication::allWindows()) {
            auto *w = qobject_cast<QQuickWindow *>(window);
            if (!w || !w->isVisible() || !w->isExposed())
                continue;
            auto snap = w->property("snapshot").toMap();
            const int serial = snap.value("serial").toInt();
            if (!serial || serial == last || snap.value("status") == "pending")
                return;
            // Let the first frame and the visual layout settle before clicking.
            static int painted = 0;
            if (painted != serial) {
                painted = serial;
                return;
            }
            if (!snap.value("lab").toBool() || !snap.value("interactive").toBool() ||
                !labOrigin(snap.value("origin").toString()))
                qFatal("not the isolated lab");
            auto item = [&](const char *name) {
                auto *it = visible(w->contentItem(), name);
                if (!it || !it->isEnabled())
                    qFatal("missing fixture item: %s", name);
                return it;
            };
            auto click = [&](const char *name) {
                auto *it = item(name);
                QTest::mouseClick(w, Qt::LeftButton, Qt::NoModifier,
                                  it->mapToScene(it->boundingRect().center()).toPoint());
            };
            const auto status = snap.value("status").toString();
            // The settings probe only exchanges controlled frames over this
            // offscreen process's pipes. Never use an installed app or Agent.
            if (QFile::exists("fixture-settings")) {
                if (status != "online" || snap.value("origin") != "https://127.0.0.1:19531")
                    qFatal("not a settings fixture");
                last = serial;
                switch (serial) {
                case 1:
                    click("openSettings");
                    QTest::qWait(60);
                    click("tabFiles");
                    QTest::qWait(40);
                    item("uploadLimit")->setProperty("text", "256");
                    item("downloadLimit")->setProperty("text", "512");
                    click("saveLimits");
                    break;
                case 2:
                    if (item("downloadLimit")->property("text") != "512" ||
                        !item("limitsSaveError")->property("text").toString().contains("未能保存"))
                        qFatal("failed preset published or lost");
                    click("saveLimits");
                    break;
                case 3: {
                    auto *saveBtn = visible(w->contentItem(), "saveLimits");
                    if (!w->property("settingsOpen").toBool() || !saveBtn || saveBtn->isEnabled())
                        qFatal("late response published preset");
                    mark("ignored");
                    break;
                }
                case 4:
                    if (!w->property("settingsOpen").toBool() || !item("saveLimits")->isEnabled())
                        qFatal("missing approved preset");
                    click("tabVideo");
                    QTest::qWait(60);
                    click("modeSmooth");
                    item("memoryLimit")->setProperty("text", "384");
                    item("viewLimit")->setProperty("text", "3");
                    click("saveVideo");
                    // A lost acknowledgement must neither close nor retry.
                    QTest::qWait(8300);
                    if (!item("videoSaveError")->property("text").toString().contains("未收到确认") ||
                        item("memoryLimit")->property("text") != "384")
                        qFatal("timeout cleared settings");
                    click("saveVideo");
                    break;
                case 5:
                    if (!w->property("settingsOpen").toBool() || !item("saveVideo")->isEnabled() ||
                        !item("videoSaveError")->property("text").toString().isEmpty())
                        qFatal("video settings did not settle on matching receipt");
                    mark("confirmed");
                    timer->stop();
                    break;
                default:
                    qFatal("unexpected settings sequence");
                }
                return;
            }
            static QString expectedDevice;
            if (status == "review-upgrade") {
                const auto review = snap.value("review").toMap();
                if (expectedDevice.size() != 36 || review.value("device") != expectedDevice ||
                    item("upgradeDevice")->property("text") != expectedDevice ||
                    !item("cancelUpgrade")->hasActiveFocus() || visible(w->contentItem(), "secret"))
                    qFatal("upgrade review is not bound to the fixture");
                static bool shown = false;
                auto response = inputFile("ui-confirm");
                if (response.isEmpty()) {
                    if (!shown) {
                        shown = true;
                        mark("review");
                    }
                    return;
                }
                if ((response != "approve" && response != "cancel") || !w->isActive())
                    qFatal("upgrade test window lost focus");
                last = serial;
                shown = false;
                click(response == "approve" ? "confirmUpgrade" : "cancelUpgrade");
                return;
            }
            if (status == "online") {
                if (!expectedDevice.isEmpty() && (!snap.value("adopted").toBool() ||
                    snap.value("devices").toList().value(0).toMap().value("id") != expectedDevice))
                    qFatal("different identity after approval");
                if (item("deviceList")->property("count").toInt() != 1 ||
                    snap.contains("verificationEmail") || visible(w->contentItem(), "signInForm"))
                    qFatal("incorrect authenticated model");
                if (!expectedDevice.isEmpty() && QFile::exists("fixture-review-logout")) {
                    // Keep the synthetic Windows identity online until the
                    // observer has checked the adopted ID and source lock.
                    static bool online = false;
                    if (!online) {
                        mark("adopted-online");
                        online = true;
                    }
                    const auto finish = inputFile("ui-finish");
                    if (finish.isEmpty())
                        return;
                    if (finish != "logout")
                        qFatal("invalid fixture logout");
                }
                last = serial;
                timer->stop();
                mark("one-device");
                click("logout");
                return;
            }
            auto *email = item("email"), *secret = item("secret");
            auto form = item("signInForm");
            const auto issue = snap.value("accountIssue").toString();
            static QString lastMark;
            const bool retryUpgrade = status == "denied" && !expectedDevice.isEmpty() &&
                                      (issue == "source-changed" || issue == "source-cancelled");
            if (!expectedDevice.isEmpty() && !retryUpgrade && (status == "denied" || status == "unavailable")) {
                mark(issue == "source-invalid" ? "source-invalid" : issue == "source-busy" ? "source-busy" : "unexpected-denial");
                timer->stop();
                return;
            }
            if (retryUpgrade) {
                if (!snap.value("canUpgrade").toBool() || !secret->property("text").toString().isEmpty() ||
                    visible(w->contentItem(), "confirmUpgrade"))
                    qFatal("unsafe adoption retry");
                if (lastMark != issue) {
                    mark(issue == "source-changed" ? "source-changed" : "source-cancelled");
                    lastMark = issue;
                }
            } else if (status == "verify" || issue == "code") {
                if (!email->property("readOnly").toBool() ||
                    email->property("text").toString() != snap.value("verificationEmail").toString() ||
                    form->property("action") != "verify" || !secret->property("text").toString().isEmpty())
                    qFatal("verification context lost");
                if (issue == "code" && !item("authFeedback")->property("text").toString().contains("过期"))
                    qFatal("wrong code feedback");
                const auto current = issue == "code" ? "expired" : "verify";
                if (lastMark != current) {
                    mark(current);
                    lastMark = current;
                }
            } else if (status == "login" && lastMark == "expired") {
                mark("cancelled");
                lastMark = "cancelled";
            }
            auto bytes = inputFile("ui-input");
            if (bytes.isEmpty())
                return;
            auto input = QJsonDocument::fromJson(bytes).object();
            bytes.fill(0);
            auto op = input.value("op").toString();
            auto value = input.value("secret").toString();
            if (op == "check-upgrade" && (status == "login" || retryUpgrade) && snap.value("canUpgrade").toBool()) {
                auto address = input.value("email").toString();
                expectedDevice = input.value("device").toString();
                if (!address.contains(QRegularExpression("^lab-[0-9a-f]{12}@example[.]invalid$")) ||
                    expectedDevice.size() != 36 || value.size() < 16)
                    qFatal("not an upgrade fixture");
                if (form->property("action") == "login")
                    click("chooseUpgrade");
                if (form->property("action") != op || secret->property("echoMode").toInt() != 2)
                    qFatal("unexpected migration form");
                email->setProperty("text", address);
            } else if (status == "login" && (op == "register" || op == "login")) {
                auto address = input.value("email").toString();
                if (!address.contains(QRegularExpression("^recover-[0-9a-f]{20}@example[.]invalid$")) ||
                    value.size() < 16)
                    qFatal("not a test identity");
                if (op == "register")
                    click("switchAccountAction");
                if (form->property("action") != op)
                    qFatal("unexpected account action");
                if (secret->property("echoMode").toInt() != 2)
                    qFatal("unexpected secret mode");
                email->setProperty("text", address);
            } else if (op == "cancel" && issue == "code") {
                last = serial;
                click("switchAccountAction");
                return;
            } else if (op != "verify" || status != "verify" ||
                       !value.contains(QRegularExpression("^[0-9]{6}$")))
                qFatal("unexpected test step");
            last = serial;
            secret->setProperty("text", value);
            click("submit");
            if (!secret->property("text").toString().isEmpty())
                qFatal("credential retained");
            return;
        }
    });
    timer->start(60);
}
Q_COREAPP_STARTUP_FUNCTION(exercise)
int main(int argc, char **argv) {
    if (argc != 1 || !QFile::exists("fixture-only"))
        return 64;
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QT_QUICK_BACKEND", "software");
    return nativeQtMain(argc, argv);
}
