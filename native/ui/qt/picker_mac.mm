#import <AppKit/AppKit.h>
#include <QtCore/QStringList>
// Native chooser only. Never preselect a location from peer-supplied text.
QStringList chooseTransferPaths(bool folder, bool receiving, bool relink, bool inbox) {
    @autoreleasepool {
        NSOpenPanel *panel = [NSOpenPanel openPanel];
        panel.canChooseDirectories = folder;
        panel.canChooseFiles = !folder;
        panel.canCreateDirectories = receiving;
        panel.allowsMultipleSelection = !receiving;
        panel.resolvesAliases = NO;
        panel.title = inbox       ? @"为此设备选择专用空目录"
                      : relink    ? @"重新选择原始来源"
                      : receiving ? @"选择文件接收目录"
                                  : (folder ? @"选择要发送的文件夹" : @"选择要发送的文件");
        panel.prompt = inbox ? @"核对目录" : relink ? @"添加" : receiving ? @"接收到这里" : @"发送";
        if ([panel runModal] != NSModalResponseOK || !panel.URL.isFileURL)
            return {};
        QStringList result;
        for (NSURL *url in panel.URLs) {
            if (!url.isFileURL)
                return {};
            result.append(QString::fromUtf8(url.fileSystemRepresentation));
        }
        return result;
    }
}
QStringList chooseSendPaths() {
    @autoreleasepool {
        NSOpenPanel *panel = [NSOpenPanel openPanel];
        panel.canChooseDirectories = YES;
        panel.canChooseFiles = YES;
        panel.canCreateDirectories = NO;
        panel.allowsMultipleSelection = YES;
        panel.resolvesAliases = NO;
        panel.title = @"选择要发送的文件或文件夹";
        panel.prompt = @"发送";
        if ([panel runModal] != NSModalResponseOK || !panel.URL.isFileURL)
            return {};
        QStringList result;
        for (NSURL *url in panel.URLs) {
            if (!url.isFileURL)
                return {};
            result.append(QString::fromUtf8(url.fileSystemRepresentation));
        }
        return result;
    }
}
QString chooseDownloadDirectory() {
    @autoreleasepool {
        NSOpenPanel *panel = [NSOpenPanel openPanel];
        panel.canChooseDirectories = YES;
        panel.canChooseFiles = NO;
        panel.canCreateDirectories = YES;
        panel.allowsMultipleSelection = NO;
        panel.resolvesAliases = NO;
        panel.title = @"选择默认下载目录";
        panel.prompt = @"选择目录";
        if ([panel runModal] != NSModalResponseOK || !panel.URL.isFileURL)
            return {};
        return QString::fromUtf8(panel.URL.fileSystemRepresentation);
    }
}
void openLocalDirectory(const QString &path) {
    if (path.isEmpty())
        return;
    @autoreleasepool {
        NSString *nsPath = [NSString stringWithUTF8String:path.toUtf8().constData()];
        BOOL isDir = NO;
        if (!nsPath || ![NSFileManager.defaultManager fileExistsAtPath:nsPath isDirectory:&isDir] || !isDir)
            return;
        [[NSWorkspace sharedWorkspace] openURL:[NSURL fileURLWithPath:nsPath isDirectory:YES]];
    }
}
