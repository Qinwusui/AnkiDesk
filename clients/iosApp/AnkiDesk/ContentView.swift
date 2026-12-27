import AnkiDeskApp
import SwiftUI

private let teal = Color(red: 0.035, green: 0.49, blue: 0.45)

final class Desk: ObservableObject, IosObserver {
    @Published var account = IosAccount(mode: "Loading", email: "", busy: false, message: nil)
    @Published var devices = IosDevices(rows: [], loading: false, issue: nil)
    @Published var phase = "Idle"
    @Published var handle = false
    @Published var canTransfer = false
    @Published var pending = false
    @Published var zh = false
    @Published var theme = "system"
    @Published var settings = false
    @Published var filePeer: String?
    private(set) var client: IosClient!

    init() {
        client = IosClient(media: AppleMedia(), observer: self)
        zh = client.chinese
        theme = client.theme ?? "system"
    }
    func t(_ cn: String, _ en: String) -> String { zh ? cn : en }
    func account(value: IosAccount) {
        account = value
        if value.mode != "SignedIn" { settings = false; filePeer = nil }
    }
    func devices(value: IosDevices) { devices = value }
    func session(phase: String) { self.phase = phase; if phase != "Active" { handle = false } }
    func floating(visible: Bool) { handle = visible }
    func transfers(available: Bool, pending: Bool) {
        canTransfer = available; self.pending = pending
        if !available { filePeer = nil }
        if pending && phase == "Idle" && !settings && filePeer == nil { filePeer = "" }
    }
    func changeLanguage() { zh.toggle(); client.language = zh ? "zh" : "en" }
}

private extension View {
    @ViewBuilder func glassCapsule() -> some View {
        if #available(iOS 26, *) { self.glassEffect(.regular.interactive(), in: Capsule()) }
        else { background(.regularMaterial, in: Capsule()).shadow(color: .black.opacity(0.1), radius: 5, y: 2) }
    }
    @ViewBuilder func primaryAction() -> some View {
        if #available(iOS 26, *) { self.buttonStyle(.glassProminent) }
        else { self.buttonStyle(.borderedProminent).buttonBorderShape(.capsule) }
    }
}

struct ContentView: View {
    @StateObject private var desk = Desk()
    @Environment(\.scenePhase) private var scene
    @State private var away: ContinuousClock.Instant?
    @State private var confirmResume = false
    @State private var locked = false

    var body: some View {
        ZStack {
            if desk.phase != "Idle" {
                RemoteDesk(desk: desk).statusBarHidden().allowsHitTesting(scene == .active && !confirmResume)
            } else if desk.account.mode == "SignedIn" {
                Devices(desk: desk)
            } else if desk.account.mode == "Loading" {
                ProgressView()
            } else {
                Account(desk: desk)
            }
            if scene != .active || confirmResume {
                Color(uiColor: .systemBackground).ignoresSafeArea()
                VStack(spacing: 20) {
                    Image(systemName: "lock.shield.fill").font(.largeTitle).foregroundStyle(teal)
                    if confirmResume && scene == .active {
                        Button(desk.t("继续远程会话", "Resume session")) {
                            confirmResume = false; desk.client.active(value: true)
                        }.primaryAction()
                        Button(desk.t("断开", "Disconnect"), role: .destructive) { desk.client.disconnect() }
                    }
                }
            }
        }
        .preferredColorScheme(desk.theme == "system" ? nil : desk.theme == "dark" ? .dark : .light)
        .tint(teal)
        .onReceive(NotificationCenter.default.publisher(for: UIApplication.protectedDataWillBecomeUnavailableNotification)) { _ in
            locked = true; desk.client.active(value: false)
        }
        .onChange(of: desk.phase) { _, phase in
            UIApplication.shared.isIdleTimerDisabled = phase == "Active" && scene == .active
            if phase == "Idle" { confirmResume = false; desk.client.active(value: scene == .active) }
        }
        .onChange(of: scene) { _, value in
            UIApplication.shared.isIdleTimerDisabled = value == .active && desk.phase == "Active"
            if value != .active {
                if away == nil { away = .now }
                desk.client.active(value: false)
            } else {
                let expired = away.map { $0.duration(to: .now) >= .seconds(30) } ?? false
                if desk.phase != "Idle" && (expired || locked) { confirmResume = true }
                locked = false; away = nil
                desk.client.active(value: !confirmResume)
                if desk.phase == "Idle" { desk.client.refresh() }
            }
        }
    }
}

private struct Account: View {
    @ObservedObject var desk: Desk
    @State private var email = ""
    @State private var password = ""
    @State private var code = ""
    private var verify: Bool { desk.account.mode == "VerifyEmail" }
    private var signup: Bool { desk.account.mode == "SignUp" }
    private var action: String {
        if verify { return desk.t("验证并登录", "Verify & sign in") }
        return signup ? desk.t("发送验证码", "Send verification code") : desk.t("登录", "Sign in")
    }
    private func submit() {
        guard !desk.account.busy else { return }
        desk.client.submit(email: email, password: password, code: code)
    }
    var body: some View {
        NavigationStack {
            GeometryReader { geo in
                ScrollView {
                    VStack(spacing: 24) {
                        VStack(spacing: 12) {
                            Image(systemName: "desktopcomputer.and.arrow.down").font(.system(size: 39, weight: .medium))
                                .foregroundStyle(.white).frame(width: 82, height: 82)
                                .background(teal.gradient, in: RoundedRectangle(cornerRadius: 23))
                            Text("AnkiDesk").font(.system(.largeTitle, design: .rounded, weight: .bold))
                            Text(verify ? desk.t("请输入邮箱收到的六位验证码", "Enter the six-digit code from your email") : desk.t("连接你的电脑和 Android 设备", "Connect to your computers and Android devices"))
                                .foregroundStyle(.secondary).font(.subheadline).multilineTextAlignment(.center)
                        }
                        if !verify {
                            Picker(desk.t("账户", "Account"), selection: Binding(get: { desk.account.mode }, set: { desk.client.mode(name: $0) })) {
                                Text(desk.t("登录", "Sign in")).tag("SignIn")
                                Text(desk.t("注册", "Sign up")).tag("SignUp")
                            }.pickerStyle(.segmented)
                        }
                        VStack(spacing: 0) {
                            HStack {
                                Image(systemName: "envelope").foregroundStyle(.secondary).frame(width: 26)
                                TextField(desk.t("邮箱地址", "Email address"), text: $email)
                                    .textContentType(.username).keyboardType(.emailAddress).textInputAutocapitalization(.never)
                                    .autocorrectionDisabled().disabled(verify).accessibilityIdentifier("email")
                            }.frame(minHeight: 56)
                            Divider().padding(.leading, 34)
                            HStack {
                                Image(systemName: verify ? "number" : "lock").foregroundStyle(.secondary).frame(width: 26)
                                if verify {
                                    TextField(desk.t("6 位验证码", "6-digit code"), text: $code).keyboardType(.numberPad).textContentType(.oneTimeCode)
                                } else {
                                    SecureField(signup ? desk.t("密码（至少 8 位）", "Password (8+ characters)") : desk.t("密码", "Password"), text: $password)
                                        .textContentType(signup ? .newPassword : .password).onSubmit(submit)
                                }
                            }.frame(minHeight: 56)
                        }.padding(.horizontal, 16).background(Color(uiColor: .secondarySystemGroupedBackground), in: RoundedRectangle(cornerRadius: 18))
                        if let message = desk.account.message { Text(message).font(.callout).foregroundStyle(.secondary) }
                        Button(action: submit) {
                            HStack { if desk.account.busy { ProgressView() }; Text(action).bold() }.frame(maxWidth: .infinity, minHeight: 32)
                        }.controlSize(.large).primaryAction().accessibilityIdentifier("submit")
                        if verify {
                            Button(desk.t("返回登录", "Back to sign in")) { code = ""; desk.client.mode(name: "SignIn") }
                        }
                    }.disabled(desk.account.busy).padding(24).frame(maxWidth: 490)
                        .frame(maxWidth: .infinity, minHeight: max(0, geo.size.height - 44))
                }.scrollDismissesKeyboard(.interactively)
            }
            .background(Color(uiColor: .systemGroupedBackground).ignoresSafeArea())
            .toolbar {
                ToolbarItem(placement: .topBarTrailing) {
                    Button(action: desk.changeLanguage) { Label(desk.t("English", "中文"), systemImage: "globe") }
                }
            }
            .onChange(of: desk.account.mode) { _, _ in password = ""; code = "" }
            .onChange(of: verify, initial: true) { _, active in if active { email = desk.account.email; password = "" } }
        }
    }
}

private struct Devices: View {
    @ObservedObject var desk: Desk
    @State private var selected: String?
    @State private var code = ""
    @State private var relay = false
    @State private var rename: IosDevice?
    @State private var name = ""
    @State private var removing: IosDevice?
    private var rows: [IosDevice] { desk.devices.rows.filter { !$0.local } }
    private func icon(_ device: IosDevice) -> String {
        switch device.platform {
        case "macos": return "desktopcomputer"
        case "android": return "smartphone"
        case "ios": return "iphone"
        default: return "pc"
        }
    }
    var body: some View {
        NavigationSplitView {
            List(selection: $selected) {
                Section(desk.t("远程连接", "Quick connect")) {
                    HStack {
                        TextField(desk.t("9 位连接码", "9-digit connection code"), text: $code)
                            .keyboardType(.numberPad).font(.title3.monospacedDigit())
                            .onChange(of: code) { _, next in code = String(next.filter { $0.isASCII && $0.isNumber }.prefix(9)) }
                        Button { desk.client.connectCode(code: code) } label: {
                            Image(systemName: "arrow.right").frame(width: 32, height: 32)
                        }.primaryAction().disabled(code.count != 9 || code.first == "0").accessibilityLabel(desk.t("连接", "Connect"))
                    }
                }
                Section(desk.t("我的设备", "My devices")) {
                    if desk.devices.issue != nil {
                        Button(desk.t("操作失败，点此刷新", "Could not update. Tap to refresh.")) { desk.client.refresh() }
                    }
                    if rows.isEmpty {
                        if desk.devices.loading { ProgressView() }
                        else { Text(desk.t("在另一台设备上登录同一账号。", "Sign in to this account on another device.")).foregroundStyle(.secondary) }
                    }
                    ForEach(rows, id: \.id) { device in
                        NavigationLink(value: device.id) {
                            HStack(spacing: 12) {
                                Image(systemName: icon(device)).foregroundStyle(teal).frame(width: 32)
                                VStack(alignment: .leading, spacing: 4) {
                                    Text(device.name).font(.headline).lineLimit(2)
                                    HStack {
                                        Circle().fill(device.online ? Color.green : .secondary).frame(width: 7, height: 7)
                                        Text(device.online ? desk.t("在线", "Online") : desk.t("离线", "Offline"))
                                    }.font(.caption).foregroundStyle(.secondary)
                                }
                                Spacer()
                                if device.online && device.platform != "ios" {
                                    Button(desk.t("连接", "Connect")) { desk.client.connect(id: device.id, relay: relay) }.buttonStyle(.borderless)
                                }
                            }.padding(.vertical, 5)
                        }
                    }
                }
            }
            .refreshable { desk.client.refresh() }
            .navigationTitle("AnkiDesk")
            .toolbar {
                ToolbarItem(placement: .topBarLeading) {
                    Button { desk.settings = true } label: { Label(desk.t("设置", "Settings"), systemImage: "gearshape") }
                }
                if desk.canTransfer {
                    ToolbarItem(placement: .topBarTrailing) {
                        Button { desk.filePeer = "" } label: { Label(desk.t("文件传输", "Transfers"), systemImage: desk.pending ? "tray.full.fill" : "tray") }
                    }
                }
            }
        } detail: {
            if let device = rows.first(where: { $0.id == selected }) {
                List {
                    Section {
                        Label(device.original, systemImage: icon(device))
                        if device.platform != "ios" {
                            Toggle(desk.t("强制中继", "Force relay"), isOn: $relay)
                            Button(desk.t("远程控制", "Remote control")) { desk.client.connect(id: device.id, relay: relay) }.disabled(!device.online)
                        }
                        if desk.canTransfer {
                            Button(desk.t("发送文件", "Send files")) { desk.filePeer = device.id }.disabled(!device.online)
                        }
                    }
                    Section {
                        Button(desk.t("编辑备注", "Edit label")) { name = device.name == device.original ? "" : device.name; rename = device }
                        Button(desk.t("忘记连接密码", "Forget connection password")) { desk.client.forget(id: device.id) }
                        Button(desk.t("移除设备", "Remove device"), role: .destructive) { removing = device }
                    }
                }.navigationTitle(device.name)
            } else { ContentUnavailableView(desk.t("选择设备", "Select a device"), systemImage: "display.2") }
        }
        .alert(desk.t("设备备注", "Device label"), isPresented: Binding(get: { rename != nil }, set: { if !$0 { rename = nil } }), presenting: rename) { device in
            TextField(device.original, text: $name)
            Button(desk.t("保存", "Save")) { desk.client.remark(id: device.id, text: name) }.disabled(name.count > 40)
            Button(desk.t("取消", "Cancel"), role: .cancel) {}
        }
        .confirmationDialog(desk.t("确定要移除设备？", "Remove this device?"), isPresented: Binding(get: { removing != nil }, set: { if !$0 { removing = nil } }), titleVisibility: .visible, presenting: removing) { device in
            Button(device.name, role: .destructive) { desk.client.revoke(id: device.id) }
        }
        .sheet(isPresented: $desk.settings) { Preferences(desk: desk) }
        .sheet(isPresented: Binding(get: { desk.filePeer != nil }, set: { if !$0 { desk.filePeer = nil } })) {
            TransferView(desk: desk).presentationDragIndicator(.visible)
        }
    }
}

private struct Preferences: View {
    @ObservedObject var desk: Desk
    @Environment(\.dismiss) private var dismiss
    @State private var quality = "smart"
    @State private var sensitivity = 100.0
    var body: some View {
        NavigationStack {
            Form {
                Section {
                    Text(desk.account.email)
                    Button(desk.t("退出登录", "Sign out"), role: .destructive) { desk.client.signOut() }
                }
                Section {
                    Picker(desk.t("画质", "Quality"), selection: $quality) {
                        Text(desk.t("智能", "Adaptive")).tag("smart")
                        Text(desk.t("流畅", "Smooth")).tag("smooth")
                        Text(desk.t("高清", "Detail")).tag("detail")
                    }.onChange(of: quality) { _, value in desk.client.quality = value }
                    VStack(alignment: .leading) {
                        Text(desk.t("触控板灵敏度", "Pointer speed") + " · \(Int(sensitivity))%")
                        Slider(value: $sensitivity, in: 50...200, step: 25).onChange(of: sensitivity) { _, value in desk.client.sensitivity = Int32(value) }
                    }
                    Picker(desk.t("外观", "Appearance"), selection: $desk.theme) {
                        Text(desk.t("跟随系统", "System")).tag("system")
                        Text(desk.t("浅色", "Light")).tag("light")
                        Text(desk.t("深色", "Dark")).tag("dark")
                    }.onChange(of: desk.theme) { _, value in desk.client.theme = value == "system" ? nil : value }
                    Button(desk.t("English", "简体中文"), action: desk.changeLanguage)
                }
            }.navigationTitle(desk.t("设置", "Settings"))
                .toolbar { Button(desk.t("完成", "Done")) { dismiss() } }
                .onAppear { quality = desk.client.quality; sensitivity = Double(desk.client.sensitivity) }
        }
    }
}

private struct RemoteDesk: View {
    @ObservedObject var desk: Desk
    @State private var right = true
    @State private var fraction = 0.24
    @GestureState private var offset = CGSize.zero
    var body: some View {
        ZStack {
            SessionView(client: desk.client).ignoresSafeArea()
            if desk.handle {
                GeometryReader { geo in
                    let width = max(1, geo.size.width - 70)
                    let height = max(1, geo.size.height - 120)
                    let x = (right ? width : 0) + 35
                    let y = 60 + height * fraction
                    VStack(spacing: 0) {
                        Button { desk.client.menu() } label: { Image(systemName: "ellipsis").frame(width: 46, height: 46) }.accessibilityLabel(desk.t("工具栏", "Tools"))
                        Divider().frame(width: 28)
                        Button { desk.client.keyboard() } label: { Image(systemName: "keyboard").frame(width: 46, height: 46) }.accessibilityLabel(desk.t("键盘", "Keyboard"))
                    }.font(.headline).foregroundStyle(.primary).glassCapsule()
                        .position(x: x + offset.width, y: y + offset.height)
                        .simultaneousGesture(DragGesture(minimumDistance: 8).updating($offset) { value, state, _ in state = value.translation }.onEnded { value in
                            right = x + value.translation.width >= geo.size.width / 2
                            fraction = min(1, max(0, fraction + value.translation.height / height))
                        })
                }
            }
        }
    }
}

private struct SessionView: UIViewControllerRepresentable {
    let client: IosClient
    func makeUIViewController(context: Context) -> UIViewController { client.sessionView() }
    func updateUIViewController(_ controller: UIViewController, context: Context) {}
}

private struct TransferView: UIViewControllerRepresentable {
    let desk: Desk
    func makeUIViewController(context: Context) -> UIViewController {
        desk.client.filesView(peer: desk.filePeer ?? "") { [weak desk] in desk?.filePeer = nil }
    }
    func updateUIViewController(_ controller: UIViewController, context: Context) {}
}
