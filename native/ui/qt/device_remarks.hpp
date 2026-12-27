#pragma once
#include <QtCore/QRegularExpression>
#include <QtCore/QSettings>
#include <QtCore/QStandardPaths>
#include <QtCore/QVariantMap>

// Only local display preferences. Neither the original device name nor its ID is changed.
namespace deviceRemarks {
inline QString file() {
    const auto dir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    return dir.isEmpty() ? QString{} : dir + "/device-remarks.ini";
}
inline bool validId(const QString &id) {
    static const QRegularExpression pattern("\\A[a-zA-Z0-9-]{1,64}\\z");
    return pattern.match(id).hasMatch();
}
inline bool validText(const QString &text) {
    static const QRegularExpression controls("[\\p{Cc}\\p{Zl}\\p{Zp}\\x{202A}-\\x{202E}\\x{2066}-\\x{2069}]");
    return text.size() <= 40 && text.isValidUtf16() && !controls.match(text).hasMatch();
}
inline QVariantMap read(const QString &path, const QString &owner) {
    QVariantMap result;
    if (path.isEmpty() || !validId(owner))
        return result;
    QSettings settings(path, QSettings::IniFormat);
    settings.beginGroup(owner);
    for (const auto &id : settings.childKeys()) {
        const auto text = settings.value(id).toString().trimmed();
        if (validId(id) && !text.isEmpty() && validText(text))
            result.insert(id, text);
    }
    return result;
}
inline bool save(const QString &path, const QString &owner, const QString &id, const QString &value) {
    const auto text = value.trimmed();
    if (path.isEmpty() || !validId(owner) || !validId(id) || !validText(text))
        return false;
    QSettings settings(path, QSettings::IniFormat);
    settings.beginGroup(owner);
    if (text.isEmpty())
        settings.remove(id);
    else
        settings.setValue(id, text);
    settings.sync();
    return settings.status() == QSettings::NoError;
}
} // namespace deviceRemarks
