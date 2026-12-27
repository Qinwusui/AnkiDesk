# AnkiDesk iOS 主控

最低 iOS / iPadOS 18.0。Xcode 工程在 `clients/iosApp/AnkiDesk.xcodeproj`。SwiftUI 负责登录、设备分栏、设置和悬浮入口。iOS 26 起使用系统玻璃，旧系统回退到系统材质。会话工具、手势、连接验证、信令和文件协议由 Kotlin 共享；视频使用 WebRTC 和 Metal。iOS 不提供被控入口。

社区构建默认不会连接到实际服务。构建前请阅读[项目说明](../README.md)中的公共构建配置和隐私注意事项。

## 构建

- 构建环境：Apple Silicon、Xcode 27.2、JDK 25。通过 `JAVA_HOME`、`ANDROID_HOME` 指定本地 SDK。iOS 构建会单独启用 `-Pankidesk.ios=true`，不改变 Android 的默认目标。
- 使用 WebRTC-SDK 150.7871.08。请将 `ANKIDESK_WEBRTC` 设为解压后的 `WebRTC.xcframework` 绝对路径（在 Xcode 构建设置中或执行脚本的 shell 环境中指定）。构建脚本会校验所选架构的二进制文件。不要将 SDK 复制到仓库中。
- Debug 使用独立标识 `io.github.ankidesk.debug`。Release 为 `io.github.ankidesk`；仅使用 Release 上传。版本号与构建号由 Xcode 设置管理。

## 验证

从项目根目录执行：

```sh
(cd clients && ./gradlew -Pankidesk.ios=true :feature:session:iosSimulatorArm64Test :ui:app:iosSimulatorArm64Test)
(cd clients && ./gradlew :ui:app:testAndroidHostTest --tests '*FileStreamTest*')
clients/iosApp/Tests/run.sh <已启动的临时模拟器UDID>
clients/iosApp/testflight.sh check
```

`Tests/run.sh` 只把测试入口编入模拟器测试框架。它在两个本机 Peer 间发送 5 类消息，再模拟被控端添加视频轨道，验证重新协商和解码。可另传 `端口 验证码文件路径` 两个参数，用专用的 `127.0.0.1` 测试后端验证注册、登录、设备列表和 WebSocket；测试后端须把该次测试的六位验证码写到模拟器可读的独立临时文件。不要使用生产库或真实 SMTP。测试命令不会登出用户的钥匙串会话。

文件接收需要明确同意或事先授权的可信设备。默认接收位置为应用内 `Inbox`，用「打开位置」调用系统分享面板，导出到“文件”。导入的文档先复制到私有目录，完成或取消时释放。自动剪贴板默认关闭，按服务器、账号、目标设备保存；退到后台暂停，返回后按已选策略继续。锁屏或离开 30 秒后需确认继续。后台不保证维持网络连接。

发布前需要补测 iOS 18 真机、横竖屏和窗口调整、外接键鼠、三种被控平台的实际屏幕和输入、TURN 中继、断网恢复、剪贴板与文档选择器。模拟器链接时 Kotlin 的 ICU 数据对象有 18.5 警告；仅设置 18.0 目标不代表已在 18.0 运行验证。

## TestFlight

1. 在 Xcode 的 Apple Accounts 中登录有签名和上传权限的团队，设置自己的签名团队，在 Xcode 和导出脚本中使用自己注册的包标识，并核对 App Store Connect 记录。也可通过本机 `ASC_KEY_PATH`、`ASC_KEY_ID`、`ASC_ISSUER_ID` 提供已获授权的团队 API 密钥；不要提交密钥或放在项目目录。
2. `clients/iosApp/testflight.sh check` 仅检查无签名 Release 归档。`archive` 生成签名归档；`upload` 会重新归档、检查包标识、验证签名后交给 Xcode 上传，不会使用之前的无签名产物。产物默认置于 `~/Library/Developer/Xcode/Archives/AnkiDesk/`。
3. 在 App Store Connect 查看处理结果及加密合规问题。应用包含 WebRTC、CPace 和设备签名，工程不预填加密豁免结论。脚本不会邀请测试者、提交外部测试审核或正式上架。
