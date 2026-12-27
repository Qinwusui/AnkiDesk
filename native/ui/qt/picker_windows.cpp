#include <QtCore/QStringList>
#include <QtGui/QGuiApplication>
#include <QtGui/QWindow>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shobjidl.h>
#include <shlobj.h>
#include <shellapi.h>
#include <memory>

// Native COM dialogs: the local user supplies both the source and destination.
QStringList chooseTransferPaths(bool folder, bool receiving, bool relink, bool inbox) {
    IFileOpenDialog *panel = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&panel))))
        return {};
    auto release = [](auto *ptr) { ptr->Release(); };
    std::unique_ptr<IFileOpenDialog, decltype(release)> owner(panel, release);
    DWORD flags = 0;
    if (FAILED(panel->GetOptions(&flags)))
        return {};
    flags |= FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_DONTADDTORECENT | FOS_NOCHANGEDIR |
             FOS_NODEREFERENCELINKS;
    if (!receiving)
        flags |= FOS_ALLOWMULTISELECT;
    if (folder)
        flags |= FOS_PICKFOLDERS;
    else
        flags |= FOS_FILEMUSTEXIST;
    if (FAILED(panel->SetOptions(flags)))
        return {};
    panel->SetTitle(inbox       ? L"为此设备选择专用空目录"
                    : relink    ? L"重新选择原始来源"
                    : receiving ? L"选择接收目录"
                                : (folder ? L"选择要发送的文件夹" : L"选择要发送的文件"));
    panel->SetOkButtonLabel(inbox ? L"核对目录" : relink ? L"添加" : receiving ? L"接收到这里" : L"发送");
    auto window = QGuiApplication::focusWindow();
    if (FAILED(panel->Show(window ? reinterpret_cast<HWND>(window->winId()) : nullptr)))
        return {};
    IShellItemArray *items = nullptr;
    if (FAILED(panel->GetResults(&items)))
        return {};
    std::unique_ptr<IShellItemArray, decltype(release)> keep(items, release);
    DWORD n = 0;
    if (FAILED(items->GetCount(&n)) || !n || (receiving && n != 1))
        return {};
    QStringList result;
    for (DWORD i = 0; i < n && i <= 64; ++i) {
        IShellItem *item = nullptr;
        if (FAILED(items->GetItemAt(i, &item)))
            return {};
        std::unique_ptr<IShellItem, decltype(release)> holder(item, release);
        PWSTR path = nullptr;
        if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
            return {};
        result.append(QString::fromWCharArray(path));
        CoTaskMemFree(path);
    }
    return result;
}
QStringList chooseSendPaths() { return chooseTransferPaths(false, false, false, false); }
QString chooseDownloadDirectory() {
    const auto dirs = chooseTransferPaths(true, true, false, false);
    return dirs.size() == 1 ? dirs.front() : QString{};
}
void openLocalDirectory(const QString &path) {
    if (path.isEmpty())
        return;
    const auto wide = path.toStdWString();
    const DWORD attrs = GetFileAttributesW(wide.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY) ||
        (attrs & FILE_ATTRIBUTE_REPARSE_POINT))
        return;
    ShellExecuteW(nullptr, L"explore", wide.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}
