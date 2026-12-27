#pragma once
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QMimeData>
#include <QtCore/QSet>
#include <QtCore/QStringList>
#include <QtCore/QUrl>

// Local clipboard and drops share this gate. Never resolve network shares,
// relative names, text pretending to be a URL, or virtual/promised files.
// The worker also opens each selected path without following symlinks.
inline QStringList fileDraft(const QList<QUrl> &urls) {
    if (urls.isEmpty() || urls.size() > 64)
        return {};
    QStringList paths;
    QSet<QString> seen;
    int bytes = 0;
    for (const auto &url : urls) {
        if (!url.isValid() || !url.isLocalFile() || !url.authority().isEmpty() || url.hasQuery() ||
            url.hasFragment())
            return {};
        auto path = QDir::fromNativeSeparators(url.toLocalFile());
        if (path.startsWith("//") || path.contains('\\') || path.contains(QChar(0)) ||
            !QDir::isAbsolutePath(path) || path.startsWith(":/") || path.contains("/../") ||
            path.contains("/./") || path.endsWith("/..") || path.endsWith("/."))
            return {};
        // Finder publishes directory URLs with a final slash. DiskSource needs
        // a nonempty final component. Strip the directory hint only, without
        // resolving links or cleaning parent references. Check links on the
        // resulting leaf, since /symlink/ may describe the link's target.
        const bool directoryHint = path.endsWith('/');
        while (path.endsWith('/'))
            path.chop(1);
        if (path.isEmpty() || path.contains("//") || seen.contains(path))
            return {};
#ifdef Q_OS_WIN
        if (path.size() < 4 || !path[0].isLetter() || path.mid(1, 2) != ":/" || path.mid(2).contains(':'))
            return {};
#endif
        // Do not permit filenames to spoof the line-oriented review dialog.
        for (auto c : path)
            if (c.category() == QChar::Other_Control || c.category() == QChar::Other_Format ||
                c == QChar(0x2028) || c == QChar(0x2029))
                return {};
        auto length = path.toUtf8().size();
        if (length >= 4096 || (bytes += int(length)) > 10000)
            return {};
        QFileInfo local(path);
        if (local.isRoot() || local.isSymLink() || local.isJunction() ||
            (!local.isDir() && (directoryHint || !local.isFile())))
            return {};
        seen.insert(path);
        paths.append(path);
    }
    return paths;
}
inline QStringList fileDraft(const QMimeData *data) {
    return data && data->hasUrls() ? fileDraft(data->urls()) : QStringList{};
}
// Apply the same checks to native picker results and to the reviewed list
// before dispatch. Never reread the clipboard when the user confirms.
inline QStringList localFileDraft(const QStringList &paths) {
    if (paths.isEmpty() || paths.size() > 64)
        return {};
    QList<QUrl> urls;
    for (const auto &path : paths)
        urls.append(QUrl::fromLocalFile(path));
    return fileDraft(urls);
}
