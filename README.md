# AnkiDesk

AnkiDesk 是一个跨平台远程桌面项目，包含原生桌面客户端、Android 客户端和 Go 服务端。支持设备列表、远程查看和控制、虚拟触控板、剪贴板与文件传输。仅在获得设备所有者授权的场景中使用。

**这个仓库是独立的社区版。** 默认没有配置可用的在线服务，也不包含任何私有环境、部署清单或签名材料。社区版使用独立的应用标识和桌面配置目录，不应覆盖已有安装。

## 项目结构

| 目录 | 内容 |
| --- | --- |
| `native/` | Windows、macOS 的 C++20 / Qt Quick 客户端与测试；见 [桌面构建说明](native/README.md) |
| `clients/` | 仅用于移动端的 Kotlin Multiplatform、Compose UI 和 Android 应用；iOS 工程为实验性目标 |
| `server/` | Go 服务、数据库迁移与集成测试 |
| `proto/` | 客户端和服务端共享的协议定义 |
| `scripts/ci/` | 可在本地复用的 CI 检查和打包脚本 |

## 本地验证

在仓库根目录运行。Go 版本以 `server/go.mod` 为准。Android 需要 JDK 25、Android SDK Platform 37 和 Build Tools 36.0.0。

```sh
python3 -B scripts/ci/check-public.py
python3 -B native/tests/check_native.py
bash scripts/ci/portable.sh
go -C server test -p 1 ./...
clients/gradlew -p clients -Parm64Only=true testAndroidHostTest :app:android:assembleDebug
```

桌面程序只从 `native/` 构建，不依赖 Java 运行时。移动端的单元和界面测试使用 Android Host Test 和 Robolectric，不需要启动模拟器。

数据库集成测试需要专用的临时数据库。未配置时这些用例会跳过；GitHub Actions 为它们单独创建 PostgreSQL 和 Redis 服务。线上联调默认关闭。

在自有开发环境中，可以在构建前设置 `ANKIDESK_BUILD_HOST`（仅主机名）和可选的 `ANKIDESK_BUILD_PORT`（默认 443）。HTTPS 和原生 TURN/TLS 共用该配置。未配置时使用保留的 `.invalid` 域名。**编入应用的地址可从二进制文件中读取**，不要把私有配置或相应构建产物上传到公开仓库。提交前请先检查暂存内容并运行 `scripts/ci/check-public.py`。

## CI/CD

- 向 `main` 推送、提交 PR 或在 Actions 手动运行：执行公开内容检查、凭据扫描、工作流检查、Go 竞态及集成测试、Android 主机单元及界面测试、Android 构建，以及 Windows x64、macOS ARM64 原生测试。
- 非 PR 构建会保存 Linux AMD64 / ARM64 服务端压缩包和未签名的 Android ARM64 候选 APK，保留 7 天。该 APK 用于检查和离线签名，不能直接安装。正式 `assembleRelease` 仍要求签名。
- 推送 `vX.Y.Z` 或 `vX.Y.Z-rc.1` 形式的标签时，所有检查通过后才创建包含上述文件及 `SHA256SUMS` 的 GitHub Release **草稿**，由维护者审核后发布。不会自动部署或连接任何现有设备。
- 桌面安装包依赖预置的媒体库、Qt 和交叉编译工具链，不使用公开 PR 触发的自托管机器。托管 CI 运行桌面测试，不产生 EXE 或 DMG。
