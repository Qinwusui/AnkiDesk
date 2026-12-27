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

## CI/CD 与下载

向 `main` 推送后，在 **Actions → CI and delivery → 对应提交 → Artifacts** 下载，保留 7 天。手动运行请选择 `main`。桌面测试与两种打包共用一台 Apple Silicon 构建机。默认使用 `macos-26`，如遇排队超时可在手动运行时改选 `macos-15`。拉取请求只做测试、编译和检查，不上传安装包，也拿不到签名密钥。

| Artifact | 内容 |
| --- | --- |
| `windows-x64` | `AnkiDesk-windows-x64.exe` 与便携 ZIP，未做 Authenticode 签名 |
| `macos-arm64` | `AnkiDesk-macos-arm64.dmg` 与应用 ZIP，临时签名、未公证 |
| `android-arm64` | 已签名 ARM64 APK。未设置社区签名密钥时为 `AnkiDesk-android-arm64-test.apk`，每次使用独立的临时密钥，不能直接覆盖上次测试包 |
| `android-arm64-unsigned` | 未签名的候选 APK，供离线签名，不能直接安装 |
| `server-linux` | Linux AMD64 和 ARM64 服务端压缩包 |

桌面包在 GitHub 托管的 Apple Silicon 构建机上从本次提交生成。Windows 另外在 MSVC 下运行原生测试。下载的构建依赖按 `scripts/ci/desktop.lock.json` 和 `native/ui/qt-arm64.lock.json` 校验，安装包不包含私有服务配置。工作流不会部署到任何设备。

### Android 社区签名

在仓库 **Settings → Secrets and variables → Actions** 中设置以下四项仓库 Secrets。使用**独立的社区版 JKS 密钥**，不要使用内部发行密钥。请安全备份；丢失密钥会影响后续覆盖升级。

- `ANKIDESK_COMMUNITY_KEYSTORE_B64`：JKS 文件的单行 Base64 内容。
- `ANKIDESK_COMMUNITY_KEY_ALIAS`：密钥别名。
- `ANKIDESK_COMMUNITY_STORE_PASSWORD`：密钥库密码。
- `ANKIDESK_COMMUNITY_KEY_PASSWORD`：密钥密码。

只设置部分 Secrets 会导致签名失败。签名在独立任务中进行，不会用带密钥的环境执行 Gradle 或项目脚本。要发布版本，将 `vX.Y.Z` 或 `vX.Y.Z-rc.1` 标签推送到 `main` 上已有的提交。仅在正式社区密钥齐全且所有检查通过后自动发布 GitHub Release，附七个文件和 `SHA256SUMS`；带后缀的版本标记为预发布。普通 `main` 推送不会发布 Release。
