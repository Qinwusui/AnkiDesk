import AnkiDeskApp
import SwiftUI

private struct AnkiPalette {
    let background: Color
    let rail: Color
    let surface: Color
    let surfaceInput: Color
    let border: Color
    let borderStrong: Color
    let textPrimary: Color
    let textSecondary: Color
    let primary: Color
    let onPrimary: Color
    let accentTint: Color
    let accentBorder: Color
    let success: Color
    let danger: Color
    let dangerSurface: Color
    let dangerFill: Color
    let isDark: Bool

    static func resolve(_ scheme: ColorScheme) -> AnkiPalette {
        scheme == .dark ? dark : light
    }

    static let dark = AnkiPalette(
        background: Color(hex: 0x0D0F12),
        rail: Color(hex: 0x111317),
        surface: Color(hex: 0x16191E),
        surfaceInput: Color(hex: 0x101317),
        border: Color(hex: 0x242931),
        borderStrong: Color(hex: 0x323944),
        textPrimary: Color(hex: 0xEDF1F2),
        textSecondary: Color(hex: 0x939FA6),
        primary: Color(hex: 0x14B8A6),
        onPrimary: Color(hex: 0x041A18),
        accentTint: Color(hex: 0x102827),
        accentBorder: Color(hex: 0x1D5A54),
        success: Color(hex: 0x22C55E),
        danger: Color(hex: 0xF87171),
        dangerSurface: Color(hex: 0x2B1314),
        dangerFill: Color(hex: 0xDC2626),
        isDark: true
    )

    static let light = AnkiPalette(
        background: Color(hex: 0xF3F5F7),
        rail: Color(hex: 0xF8F9FA),
        surface: Color(hex: 0xFFFFFF),
        surfaceInput: Color(hex: 0xF1F4F6),
        border: Color(hex: 0xE2E7EB),
        borderStrong: Color(hex: 0xCDD5DC),
        textPrimary: Color(hex: 0x111619),
        textSecondary: Color(hex: 0x55626B),
        primary: Color(hex: 0x0C746C),
        onPrimary: Color(hex: 0xFFFFFF),
        accentTint: Color(hex: 0xE7F5F3),
        accentBorder: Color(hex: 0xA8DCD6),
        success: Color(hex: 0x15803D),
        danger: Color(hex: 0xC81E1E),
        dangerSurface: Color(hex: 0xFDECEC),
        dangerFill: Color(hex: 0xC81E1E),
        isDark: false
    )
}

private extension Color {
    init(hex: UInt32) {
        self.init(
            red: Double((hex >> 16) & 0xFF) / 255.0,
            green: Double((hex >> 8) & 0xFF) / 255.0,
            blue: Double(hex & 0xFF) / 255.0
        )
    }
}

private struct ParticleMote {
    let xFrac: Double
    let yFrac: Double
    let radius: Double
    let speed: Double
    let swayAmp: Double
    let phase: Double
    let alpha: Double
    let accent: Bool
}

private let particleMotes: [ParticleMote] = (0..<26).map { idx in
    let seed = Double((idx * 37 + 13) % 100)
    let depth = Double((idx * 73) % 100) / 100.0
    return ParticleMote(
        xFrac: Double((idx * 41 + 7) % 100) / 100.0,
        yFrac: Double((idx * 29 + 19) % 100) / 100.0,
        radius: 2.4 + depth * 3.8,
        speed: 0.018 + depth * 0.028,
        swayAmp: 0.008 + (seed / 100.0) * 0.014,
        phase: (Double(idx) * 0.9).truncatingRemainder(dividingBy: 2.0 * .pi),
        alpha: 0.14 + depth * 0.24,
        accent: idx % 4 == 0
    )
}

private struct ParticleBackdrop: View {
    @Environment(\.colorScheme) private var scheme
    @Environment(\.accessibilityReduceMotion) private var reduceMotion
    @State private var startTime = Date()

    var body: some View {
        let palette = AnkiPalette.resolve(scheme)
        ZStack {
            palette.background.ignoresSafeArea()
            TimelineView(.animation(paused: reduceMotion)) { timeline in
                let elapsed = reduceMotion ? 0.0 : timeline.date.timeIntervalSince(startTime)
                Canvas { context, size in
                    let base = palette.isDark ? Color(hex: 0xD6F4F0) : Color(hex: 0x52767A)
                    let accent = palette.isDark ? Color(hex: 0x2DD4BF) : Color(hex: 0x0C746C)
                    for mote in particleMotes {
                        let y = (mote.yFrac + elapsed * mote.speed).truncatingRemainder(dividingBy: 1.0) * size.height
                        let sway = sin(elapsed * 0.9 + mote.phase) * mote.swayAmp * size.width
                        let rawX = mote.xFrac * size.width + sway + size.width
                        let x = rawX.truncatingRemainder(dividingBy: max(1.0, size.width))
                        let tint = mote.accent ? accent : base
                        let r = mote.radius
                        let center = CGPoint(x: x, y: y)
                        let rect = CGRect(x: x - r, y: y - r, width: r * 2, height: r * 2)
                        context.fill(
                            Path(ellipseIn: rect),
                            with: .radialGradient(
                                Gradient(colors: [tint.opacity(mote.alpha), tint.opacity(mote.alpha * 0.3), .clear]),
                                center: center,
                                startRadius: 0,
                                endRadius: r
                            )
                        )
                    }
                }
            }
            .ignoresSafeArea()
            .allowsHitTesting(false)
        }
    }
}

final class Desk: ObservableObject, IosObserver {
    @Published var account = IosAccount(mode: "Loading", email: "", busy: false, message: nil, cooldownSeconds: 0, captcha: nil, captchaLoading: false, captchaError: nil)
    @Published var devices = IosDevices(rows: [], loading: false, issue: nil)
    @Published var phase = "Idle"
    @Published var handle = false
    @Published var canTransfer = false
    @Published var pending = false
    @Published var zh = false
    @Published var theme = "system"
    @Published var settings = false
    @Published var showProxySheet = false
    @Published var proxy = IosProxyState(mode: "direct", host: "", port: 0, username: "", hasPassword: false, degraded: false, testing: false)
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
    func proxy(value: IosProxyState) { self.proxy = value }
    var proxySummary: String {
        if proxy.degraded { return t("代理不可用，已临时降级直连", "Proxy unavailable (direct fallback)") }
        switch proxy.mode {
        case "system": return t("跟随系统代理", "System proxy")
        case "http": return "HTTP \(proxy.host):\(proxy.port)"
        case "socks5": return "SOCKS5 \(proxy.host):\(proxy.port)"
        default: return t("直连", "Direct")
        }
    }
    func transfers(available: Bool, pending: Bool) {
        canTransfer = available; self.pending = pending
        if !available { filePeer = nil }
        if pending && phase == "Idle" && !settings && filePeer == nil { filePeer = "" }
    }
    func changeLanguage() { zh.toggle(); client.language = zh ? "zh" : "en" }
    func toggleTheme(currentScheme: ColorScheme) {
        let nextDark = theme == "system" ? (currentScheme != .dark) : (theme != "dark")
        theme = nextDark ? "dark" : "light"
        client.theme = theme
    }
}

private extension View {
    func matteCard(palette: AnkiPalette, radius: CGFloat = 14, strong: Bool = false) -> some View {
        background(palette.surface, in: RoundedRectangle(cornerRadius: radius))
            .overlay(RoundedRectangle(cornerRadius: radius).stroke(strong ? palette.borderStrong : palette.border, lineWidth: 1))
    }
    func mattePill(palette: AnkiPalette) -> some View {
        background(palette.surface, in: Capsule())
            .overlay(Capsule().stroke(palette.borderStrong, lineWidth: 1))
            .shadow(color: .black.opacity(palette.isDark ? 0.35 : 0.14), radius: 6, y: 2)
    }
    func primaryMatte(palette: AnkiPalette) -> some View {
        background(palette.primary, in: RoundedRectangle(cornerRadius: 12))
            .foregroundStyle(palette.onPrimary)
    }
}

struct ContentView: View {
    @StateObject private var desk = Desk()
    @Environment(\.scenePhase) private var scene
    @Environment(\.colorScheme) private var systemScheme
    @State private var away: ContinuousClock.Instant?
    @State private var confirmResume = false
    @State private var locked = false

    private var effectiveScheme: ColorScheme {
        switch desk.theme {
        case "dark": return .dark
        case "light": return .light
        default: return systemScheme
        }
    }

    var body: some View {
        let palette = AnkiPalette.resolve(effectiveScheme)
        ZStack {
            if desk.phase != "Idle" {
                RemoteDesk(desk: desk).statusBarHidden().allowsHitTesting(scene == .active && !confirmResume)
            } else if desk.account.mode == "SignedIn" {
                Devices(desk: desk)
            } else if desk.account.mode == "Loading" {
                ZStack {
                    ParticleBackdrop()
                    ProgressView().tint(palette.primary)
                }
            } else {
                Account(desk: desk)
            }
            if desk.proxy.degraded && desk.phase == "Idle" && !desk.showProxySheet {
                VStack {
                    HStack(spacing: 10) {
                        Image(systemName: "exclamationmark.triangle.fill").foregroundStyle(.orange)
                        Text(desk.t("代理不可用，已临时降级直连", "Proxy unavailable · direct"))
                            .font(.footnote.weight(.medium))
                            .foregroundStyle(palette.textPrimary)
                        Spacer()
                        Button(desk.t("重试", "Retry")) { desk.client.retryProxy() }
                            .font(.footnote.weight(.semibold))
                        Button(desk.t("设置", "Settings")) { desk.showProxySheet = true }
                            .font(.footnote.weight(.semibold))
                    }
                    .padding(.horizontal, 14)
                    .padding(.vertical, 10)
                    .matteCard(palette: palette, radius: 12, strong: true)
                    .padding(.horizontal, 16)
                    .padding(.top, 8)
                    Spacer()
                }
            }
            if scene != .active || confirmResume {
                palette.background.ignoresSafeArea()
                VStack(spacing: 20) {
                    Image(systemName: "lock.shield.fill").font(.largeTitle).foregroundStyle(palette.primary)
                    if confirmResume && scene == .active {
                        Button {
                            confirmResume = false; desk.client.active(value: true)
                        } label: {
                            Label(desk.t("继续会话", "Resume"), systemImage: "play.fill")
                                .font(.headline).padding(.horizontal, 20).padding(.vertical, 12)
                        }.primaryMatte(palette: palette)
                        Button(role: .destructive) { desk.client.disconnect() } label: {
                            Label(desk.t("断开", "Disconnect"), systemImage: "xmark")
                        }
                    }
                }
            }
        }
        .preferredColorScheme(desk.theme == "system" ? nil : desk.theme == "dark" ? .dark : .light)
        .tint(palette.primary)
        .sheet(isPresented: $desk.showProxySheet) { ProxySheet(desk: desk) }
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
    @Environment(\.colorScheme) private var scheme
    @State private var email = ""
    @State private var password = ""
    @State private var code = ""
    private var verify: Bool { desk.account.mode == "VerifyEmail" }
    private var signup: Bool { desk.account.mode == "SignUp" }
    private var inCooldown: Bool { signup && desk.account.cooldownSeconds > 0 }
    private var action: String {
        if verify { return desk.t("验证并登录", "Verify") }
        if inCooldown { return desk.t("\(desk.account.cooldownSeconds)s 后可重新获取", "Resend in \(desk.account.cooldownSeconds)s") }
        return signup ? desk.t("发送验证码", "Send code") : desk.t("登录", "Sign in")
    }
    private var actionIcon: String {
        if verify { return "checkmark.shield" }
        return signup ? "envelope.badge" : "arrow.right"
    }
    private func submit() {
        guard !desk.account.busy && !inCooldown else { return }
        desk.client.submit(email: email, password: password, code: code)
    }
    var body: some View {
        let palette = AnkiPalette.resolve(scheme)
        NavigationStack {
            GeometryReader { geo in
                ZStack {
                    ParticleBackdrop()
                    ScrollView {
                        VStack(spacing: 20) {
                            VStack(spacing: 10) {
                                Text("AD")
                                    .font(.system(size: 20, weight: .bold, design: .rounded))
                                    .foregroundStyle(palette.onPrimary)
                                    .frame(width: 56, height: 56)
                                    .background(palette.primary, in: RoundedRectangle(cornerRadius: 14))
                                Text("AnkiDesk")
                                    .font(.system(.title2, design: .rounded, weight: .bold))
                                    .foregroundStyle(palette.textPrimary)
                                Text(verify ? desk.t("输入邮箱收到的 6 位验证码", "Enter the 6-digit code from your email") : desk.t("端到端加密 · 跨平台远程控制", "E2E encrypted remote desktop"))
                                    .foregroundStyle(palette.textSecondary)
                                    .font(.subheadline)
                                    .multilineTextAlignment(.center)
                            }
                            VStack(spacing: 16) {
                                if !verify {
                                    Picker(desk.t("账户", "Account"), selection: Binding(get: { desk.account.mode }, set: { desk.client.mode(name: $0) })) {
                                        Text(desk.t("登录", "Sign in")).tag("SignIn")
                                        Text(desk.t("注册", "Sign up")).tag("SignUp")
                                    }.pickerStyle(.segmented)
                                }
                                VStack(spacing: 0) {
                                    HStack(spacing: 10) {
                                        Image(systemName: "envelope").foregroundStyle(palette.textSecondary).frame(width: 22)
                                        TextField(desk.t("邮箱地址", "Email address"), text: $email)
                                            .textContentType(.username).keyboardType(.emailAddress).textInputAutocapitalization(.never)
                                            .autocorrectionDisabled().disabled(verify).accessibilityIdentifier("email")
                                    }.frame(minHeight: 48).padding(.horizontal, 12)
                                    Divider().background(palette.border)
                                    HStack(spacing: 10) {
                                        Image(systemName: verify ? "number" : "lock").foregroundStyle(palette.textSecondary).frame(width: 22)
                                        if verify {
                                            TextField(desk.t("6 位验证码", "6-digit code"), text: $code)
                                                .keyboardType(.numberPad).textContentType(.oneTimeCode)
                                        } else {
                                            SecureField(signup ? desk.t("密码（至少 8 位）", "Password (8+ chars)") : desk.t("密码", "Password"), text: $password)
                                                .textContentType(signup ? .newPassword : .password).onSubmit(submit)
                                        }
                                    }.frame(minHeight: 48).padding(.horizontal, 12)
                                }
                                .background(palette.surfaceInput, in: RoundedRectangle(cornerRadius: 10))
                                .overlay(RoundedRectangle(cornerRadius: 10).stroke(palette.border, lineWidth: 1))
                                if let message = desk.account.message {
                                    Text(message).font(.callout).foregroundStyle(palette.textSecondary).frame(maxWidth: .infinity, alignment: .leading)
                                }
                                Button(action: submit) {
                                    HStack(spacing: 8) {
                                        if desk.account.busy { ProgressView().tint(palette.onPrimary) }
                                        else if !inCooldown { Image(systemName: actionIcon) }
                                        Text(action).fontWeight(.semibold)
                                    }
                                    .frame(maxWidth: .infinity, minHeight: 46)
                                }
                                .primaryMatte(palette: palette)
                                .disabled(desk.account.busy || inCooldown)
                                .opacity(inCooldown ? 0.6 : 1)
                                .accessibilityIdentifier("submit")
                                if verify {
                                    Button { code = ""; desk.client.mode(name: "SignIn") } label: {
                                        Label(desk.t("返回登录", "Back"), systemImage: "chevron.left")
                                    }.foregroundStyle(palette.textSecondary)
                                }
                            }
                            .padding(20)
                            .matteCard(palette: palette, radius: 16, strong: true)
                        }
                        .disabled(desk.account.busy)
                        .padding(20)
                        .frame(maxWidth: 440)
                        .frame(maxWidth: .infinity, minHeight: max(0, geo.size.height - 44))
                    }
                    .scrollDismissesKeyboard(.interactively)
                }
            }
            .sheet(isPresented: Binding(
                get: { desk.account.captcha != nil || desk.account.captchaLoading },
                set: { if !$0 { desk.client.dismissCaptcha() } }
            )) {
                SliderCaptchaSheet(desk: desk)
                    .presentationDetents([.medium])
            }
            .toolbar {
                ToolbarItem(placement: .topBarTrailing) {
                    HStack(spacing: 8) {
                        Button { desk.showProxySheet = true } label: {
                            ZStack(alignment: .topTrailing) {
                                Image(systemName: "gearshape")
                                    .foregroundStyle(palette.textPrimary)
                                    .frame(width: 34, height: 34)
                                    .background(palette.surface, in: RoundedRectangle(cornerRadius: 9))
                                    .overlay(RoundedRectangle(cornerRadius: 9).stroke(palette.border, lineWidth: 1))
                                if desk.proxy.mode != "direct" {
                                    Circle()
                                        .fill(desk.proxy.degraded ? Color.orange : palette.primary)
                                        .frame(width: 8, height: 8)
                                        .padding(4)
                                }
                            }
                        }.accessibilityLabel(desk.t("代理设置", "Proxy settings"))
                        Button(action: desk.changeLanguage) {
                            Image(systemName: "globe")
                                .foregroundStyle(palette.textPrimary)
                                .frame(width: 34, height: 34)
                                .background(palette.surface, in: RoundedRectangle(cornerRadius: 9))
                                .overlay(RoundedRectangle(cornerRadius: 9).stroke(palette.border, lineWidth: 1))
                        }.accessibilityLabel(desk.t("English", "中文"))
                        Button { desk.toggleTheme(currentScheme: scheme) } label: {
                            Image(systemName: palette.isDark ? "sun.max" : "moon")
                                .foregroundStyle(palette.textPrimary)
                                .frame(width: 34, height: 34)
                                .background(palette.surface, in: RoundedRectangle(cornerRadius: 9))
                                .overlay(RoundedRectangle(cornerRadius: 9).stroke(palette.border, lineWidth: 1))
                        }.accessibilityLabel(desk.t("切换主题", "Toggle theme"))
                    }
                }
            }
            .onChange(of: desk.account.mode) { _, _ in password = ""; code = "" }
            .onChange(of: verify, initial: true) { _, active in if active { email = desk.account.email; password = "" } }
        }
    }
}

private struct Devices: View {
    @ObservedObject var desk: Desk
    @Environment(\.colorScheme) private var scheme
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
        let palette = AnkiPalette.resolve(scheme)
        NavigationSplitView {
            ZStack {
                ParticleBackdrop()
                List(selection: $selected) {
                    Section {
                        HStack(spacing: 10) {
                            Image(systemName: "number").foregroundStyle(palette.textSecondary)
                            TextField(desk.t("9 位连接码", "9-digit code"), text: $code)
                                .keyboardType(.numberPad)
                                .font(.body.monospacedDigit())
                                .onChange(of: code) { _, next in code = String(next.filter { $0.isASCII && $0.isNumber }.prefix(9)) }
                            Button { desk.client.connectCode(code: code) } label: {
                                Image(systemName: "arrow.up.right")
                                    .font(.headline)
                                    .frame(width: 38, height: 38)
                            }
                            .primaryMatte(palette: palette)
                            .opacity((code.count == 9 && code.first != "0") ? 1 : 0.45)
                            .disabled(code.count != 9 || code.first == "0")
                            .accessibilityLabel(desk.t("连接", "Connect"))
                        }
                        .listRowBackground(palette.surface)
                    } header: {
                        Text(desk.t("远程连接", "Quick connect")).foregroundStyle(palette.textSecondary)
                    }
                    Section {
                        if desk.devices.issue != nil {
                            Button { desk.client.refresh() } label: {
                                Label(desk.t("操作失败，点此刷新", "Could not update. Tap to refresh."), systemImage: "arrow.clockwise")
                            }.foregroundStyle(palette.danger).listRowBackground(palette.surface)
                        }
                        if rows.isEmpty {
                            if desk.devices.loading {
                                ProgressView().tint(palette.primary).listRowBackground(palette.surface)
                            } else {
                                Text(desk.t("在另一台设备上登录同一账号。", "Sign in on another device."))
                                    .foregroundStyle(palette.textSecondary)
                                    .listRowBackground(palette.surface)
                            }
                        }
                        ForEach(rows, id: \.id) { device in
                            NavigationLink(value: device.id) {
                                HStack(spacing: 12) {
                                    ZStack(alignment: .bottomTrailing) {
                                        Image(systemName: icon(device))
                                            .font(.system(size: 16, weight: .medium))
                                            .foregroundStyle(device.online ? palette.primary : palette.textSecondary)
                                            .frame(width: 36, height: 36)
                                            .background(device.online ? palette.accentTint : palette.surfaceInput, in: RoundedRectangle(cornerRadius: 10))
                                            .overlay(RoundedRectangle(cornerRadius: 10).stroke(device.online ? palette.accentBorder : palette.border, lineWidth: 1))
                                        Circle()
                                            .fill(device.online ? palette.success : palette.textSecondary)
                                            .frame(width: 8, height: 8)
                                            .overlay(Circle().stroke(palette.surface, lineWidth: 1.5))
                                    }
                                    VStack(alignment: .leading, spacing: 3) {
                                        Text(device.name).font(.headline).foregroundStyle(palette.textPrimary).lineLimit(2)
                                        Text(device.online ? desk.t("在线", "Online") : desk.t("离线", "Offline"))
                                            .font(.caption)
                                            .foregroundStyle(device.online ? palette.success : palette.textSecondary)
                                    }
                                    Spacer()
                                    if device.online && device.platform != "ios" {
                                        Button {
                                            desk.client.connect(id: device.id, relay: relay)
                                        } label: {
                                            Image(systemName: "arrow.up.right")
                                                .font(.subheadline.weight(.semibold))
                                                .foregroundStyle(palette.onPrimary)
                                                .frame(width: 32, height: 32)
                                                .background(palette.primary, in: RoundedRectangle(cornerRadius: 9))
                                        }
                                        .buttonStyle(.borderless)
                                        .accessibilityLabel(desk.t("连接", "Connect"))
                                    }
                                }.padding(.vertical, 4)
                            }
                            .listRowBackground(palette.surface)
                        }
                    } header: {
                        Text(desk.t("我的设备", "My devices")).foregroundStyle(palette.textSecondary)
                    }
                }
                .scrollContentBackground(.hidden)
                .refreshable { desk.client.refresh() }
            }
            .navigationTitle("AnkiDesk")
            .toolbar {
                ToolbarItem(placement: .topBarLeading) {
                    Button { desk.settings = true } label: {
                        Image(systemName: "gearshape").foregroundStyle(palette.textPrimary)
                    }.accessibilityLabel(desk.t("设置", "Settings"))
                }
                ToolbarItem(placement: .topBarTrailing) {
                    HStack(spacing: 10) {
                        Button { desk.client.refresh() } label: {
                            Image(systemName: "arrow.clockwise").foregroundStyle(palette.textPrimary)
                        }.accessibilityLabel(desk.t("刷新", "Refresh"))
                        if desk.canTransfer {
                            Button { desk.filePeer = "" } label: {
                                Image(systemName: desk.pending ? "tray.full.fill" : "arrow.left.arrow.right")
                                    .foregroundStyle(desk.pending ? palette.primary : palette.textPrimary)
                            }.accessibilityLabel(desk.t("文件传输", "Transfers"))
                        }
                    }
                }
            }
        } detail: {
            ZStack {
                ParticleBackdrop()
                if let device = rows.first(where: { $0.id == selected }) {
                    List {
                        Section {
                            Label(device.original, systemImage: icon(device)).foregroundStyle(palette.textPrimary)
                                .listRowBackground(palette.surface)
                            if device.platform != "ios" {
                                Toggle(desk.t("强制中继", "Force relay"), isOn: $relay)
                                    .listRowBackground(palette.surface)
                                Button {
                                    desk.client.connect(id: device.id, relay: relay)
                                } label: {
                                    Label(desk.t("连接", "Connect"), systemImage: "arrow.up.right")
                                        .foregroundStyle(palette.primary)
                                }
                                .disabled(!device.online)
                                .listRowBackground(palette.surface)
                            }
                            if desk.canTransfer {
                                Button { desk.filePeer = device.id } label: {
                                    Label(desk.t("发送文件", "Send files"), systemImage: "arrow.up.doc")
                                        .foregroundStyle(palette.textPrimary)
                                }
                                .disabled(!device.online)
                                .listRowBackground(palette.surface)
                            }
                        }
                        Section {
                            Button { name = device.name == device.original ? "" : device.name; rename = device } label: {
                                Label(desk.t("编辑备注", "Edit label"), systemImage: "pencil")
                            }.listRowBackground(palette.surface)
                            Button { desk.client.forget(id: device.id) } label: {
                                Label(desk.t("忘记连接密码", "Forget password"), systemImage: "key.slash")
                            }.listRowBackground(palette.surface)
                            Button(role: .destructive) { removing = device } label: {
                                Label(desk.t("移除设备", "Remove device"), systemImage: "trash")
                            }.listRowBackground(palette.surface)
                        }
                    }
                    .scrollContentBackground(.hidden)
                    .navigationTitle(device.name)
                } else {
                    ContentUnavailableView(desk.t("选择设备", "Select a device"), systemImage: "display.2")
                        .foregroundStyle(palette.textSecondary)
                }
            }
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
    @Environment(\.colorScheme) private var scheme
    @State private var quality = "smart"
    @State private var sensitivity = 100.0
    var body: some View {
        let palette = AnkiPalette.resolve(scheme)
        NavigationStack {
            ZStack {
                palette.background.ignoresSafeArea()
                Form {
                    Section {
                        Label(desk.account.email, systemImage: "person.circle")
                            .foregroundStyle(palette.textPrimary)
                            .listRowBackground(palette.surface)
                        Button(role: .destructive) { desk.client.signOut() } label: {
                            Label(desk.t("退出登录", "Sign out"), systemImage: "rectangle.portrait.and.arrow.right")
                        }.listRowBackground(palette.surface)
                    }
                    Section {
                        Picker(selection: $quality) {
                            Text(desk.t("智能", "Adaptive")).tag("smart")
                            Text(desk.t("流畅", "Smooth")).tag("smooth")
                            Text(desk.t("高清", "Detail")).tag("detail")
                        } label: {
                            Label(desk.t("画质", "Quality"), systemImage: "sparkles")
                        }
                        .onChange(of: quality) { _, value in desk.client.quality = value }
                        .listRowBackground(palette.surface)

                        VStack(alignment: .leading) {
                            Label(desk.t("触控板灵敏度", "Pointer speed") + " · \(Int(sensitivity))%", systemImage: "hand.point.up.left")
                            Slider(value: $sensitivity, in: 50...200, step: 25)
                                .tint(palette.primary)
                                .onChange(of: sensitivity) { _, value in desk.client.sensitivity = Int32(value) }
                        }.listRowBackground(palette.surface)

                        Picker(selection: $desk.theme) {
                            Text(desk.t("跟随系统", "System")).tag("system")
                            Text(desk.t("浅色", "Light")).tag("light")
                            Text(desk.t("深色", "Dark")).tag("dark")
                        } label: {
                            Label(desk.t("外观", "Appearance"), systemImage: palette.isDark ? "moon" : "sun.max")
                        }
                        .onChange(of: desk.theme) { _, value in desk.client.theme = value == "system" ? nil : value }
                        .listRowBackground(palette.surface)

                        Button(action: desk.changeLanguage) {
                            Label(desk.t("English", "简体中文"), systemImage: "globe")
                        }.listRowBackground(palette.surface)
                    }
                    Section(desk.t("网络", "Network")) {
                        Button { desk.showProxySheet = true } label: {
                            HStack {
                                Label(desk.t("网络代理", "Network Proxy"), systemImage: "network")
                                    .foregroundStyle(palette.textPrimary)
                                Spacer()
                                Text(desk.proxySummary)
                                    .font(.footnote)
                                    .foregroundStyle(desk.proxy.degraded ? Color.orange : palette.textSecondary)
                            }
                        }.listRowBackground(palette.surface)
                        if desk.proxy.degraded {
                            Button { desk.client.retryProxy() } label: {
                                Label(desk.t("重新测试代理", "Retry proxy"), systemImage: "arrow.clockwise")
                            }.listRowBackground(palette.surface)
                        }
                    }
                }
                .scrollContentBackground(.hidden)
            }
            .navigationTitle(desk.t("设置", "Settings"))
            .toolbar {
                Button { dismiss() } label: {
                    Image(systemName: "checkmark").foregroundStyle(palette.primary)
                }.accessibilityLabel(desk.t("完成", "Done"))
            }
            .onAppear { quality = desk.client.quality; sensitivity = Double(desk.client.sensitivity) }
        }
    }
}

private struct RemoteDesk: View {
    @ObservedObject var desk: Desk
    @Environment(\.colorScheme) private var scheme
    @State private var right = true
    @State private var fraction = 0.24
    @GestureState private var offset = CGSize.zero
    var body: some View {
        let palette = AnkiPalette.resolve(scheme)
        ZStack {
            SessionView(client: desk.client).ignoresSafeArea()
            if desk.handle {
                GeometryReader { geo in
                    let width = max(1, geo.size.width - 70)
                    let height = max(1, geo.size.height - 120)
                    let x = (right ? width : 0) + 35
                    let y = 60 + height * fraction
                    VStack(spacing: 0) {
                        Button { desk.client.menu() } label: {
                            Image(systemName: "ellipsis")
                                .foregroundStyle(palette.textPrimary)
                                .frame(width: 46, height: 46)
                        }.accessibilityLabel(desk.t("工具栏", "Tools"))
                        Rectangle().fill(palette.border).frame(width: 28, height: 1)
                        Button { desk.client.keyboard() } label: {
                            Image(systemName: "keyboard")
                                .foregroundStyle(palette.primary)
                                .frame(width: 46, height: 46)
                        }.accessibilityLabel(desk.t("键盘", "Keyboard"))
                    }
                    .font(.headline)
                    .mattePill(palette: palette)
                    .position(x: x + offset.width, y: y + offset.height)
                    .simultaneousGesture(
                        DragGesture(minimumDistance: 8)
                            .updating($offset) { value, state, _ in state = value.translation }
                            .onEnded { value in
                                right = x + value.translation.width >= geo.size.width / 2
                                fraction = min(1, max(0, fraction + value.translation.height / height))
                            }
                    )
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

private struct ProxySheet: View {
    @ObservedObject var desk: Desk
    @Environment(\.dismiss) private var dismiss
    @Environment(\.colorScheme) private var scheme
    @State private var mode = "direct"
    @State private var host = ""
    @State private var portText = ""
    @State private var username = ""
    @State private var password = ""
    @State private var keepSaved = false
    @State private var showPwd = false
    @State private var localError: String?
    @State private var testing = false
    @State private var testedKey: String?
    @State private var testResult: IosProxyTestResult?
    @State private var confirmReconnect = false
    @State private var splitting = false

    private var isManual: Bool { mode == "http" || mode == "socks5" }
    private var draftKey: String {
        let passTag = !password.isEmpty ? "N:\(password)" : (keepSaved ? "KEEP" : "NONE")
        return "\(mode)|\(host.trimmingCharacters(in: .whitespaces))|\(portText.trimmingCharacters(in: .whitespaces))|\(username)|\(passTag)"
    }
    private var canSave: Bool {
        if testing { return false }
        if !isManual { return true }
        return testedKey == draftKey && testResult?.controlOk == true
    }

    private func maybeSplitUri(_ raw: String) {
        guard !splitting else { return }
        let s = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !s.isEmpty else { return }
        if s.contains("://"), let url = URL(string: s), let scheme = url.scheme?.lowercased(),
           ["http", "socks5", "socks5h"].contains(scheme), let h = url.host, let p = url.port {
            splitting = true
            mode = scheme.hasPrefix("socks") ? "socks5" : "http"
            host = h
            portText = String(p)
            if let u = url.user { username = u }
            if let pw = url.password, !pw.isEmpty { password = pw; keepSaved = false }
            localError = nil
            splitting = false
        } else if !s.contains("://"), let colon = s.lastIndex(of: ":"),
                  let p = Int(s[s.index(after: colon)...]), (1...65535).contains(p) {
            let h = String(s[..<colon]).trimmingCharacters(in: CharacterSet(charactersIn: "[]"))
            guard !h.isEmpty, !h.contains(" ") else { return }
            splitting = true
            host = h
            portText = String(p)
            localError = nil
            splitting = false
        }
    }

    private func errorText(_ code: String?) -> String {
        switch code {
        case "proxy-auth-failed": return desk.t("代理认证失败", "Proxy authentication failed")
        case "proxy-unreachable": return desk.t("无法连接代理", "Proxy unreachable")
        case "proxy-timeout": return desk.t("连接代理超时", "Proxy timeout")
        case "server-unreachable": return desk.t("代理已连通但服务不可达", "Service unreachable via proxy")
        case "relay-timeout": return desk.t("中继超时（媒体可能受限）", "Relay timeout (media limited)")
        case "relay-unreachable": return desk.t("中继不可达（媒体可能受限）", "Relay unreachable (media limited)")
        default: return code ?? desk.t("连接失败", "Failed")
        }
    }

    private func validate() -> Int? {
        let h = host.trimmingCharacters(in: .whitespaces)
        guard !h.isEmpty, h.count <= 253 else {
            localError = desk.t("请输入有效的代理主机地址。", "Enter a valid host.")
            return nil
        }
        guard let p = Int(portText.trimmingCharacters(in: .whitespaces)), (1...65535).contains(p) else {
            localError = desk.t("请输入 1–65535 之间的端口。", "Enter a port between 1 and 65535.")
            return nil
        }
        localError = nil
        return p
    }

    private func runTest() {
        guard let p = validate() else { return }
        testing = true
        let key = draftKey
        desk.client.testProxy(mode: mode, host: host.trimmingCharacters(in: .whitespaces), port: Int32(p),
                              username: username, password: password, keepSavedPassword: keepSaved) { res in
            testing = false
            testedKey = key
            testResult = res
        }
    }

    private func commitSave() {
        let p = isManual ? (Int(portText.trimmingCharacters(in: .whitespaces)) ?? 0) : 0
        desk.client.saveProxy(mode: mode, host: isManual ? host.trimmingCharacters(in: .whitespaces) : "",
                              port: Int32(p), username: isManual ? username : "",
                              password: isManual ? password : "", keepSavedPassword: isManual && keepSaved) { ok in
            if ok.boolValue {
                password = ""
                dismiss()
            } else {
                localError = desk.t("请先通过信令连通性测试。", "Pass signaling test first.")
            }
        }
    }

    var body: some View {
        let palette = AnkiPalette.resolve(scheme)
        NavigationStack {
            ZStack {
                palette.background.ignoresSafeArea()
                Form {
                    Section {
                        Picker(desk.t("模式", "Mode"), selection: $mode) {
                            Text(desk.t("直连", "Direct")).tag("direct")
                            Text(desk.t("系统", "System")).tag("system")
                            Text("HTTP").tag("http")
                            Text("SOCKS5").tag("socks5")
                        }
                        .pickerStyle(.segmented)
                        .listRowBackground(palette.surface)
                        Text(mode == "direct"
                             ? desk.t("直接连接服务。切回直连保存后，将立即删除已保存的代理密码。", "Connect directly. Saving deletes stored proxy password.")
                             : mode == "system"
                             ? desk.t("跟随系统代理及 PAC。保存后立即删除已保存的代理密码。", "Follow OS proxy/PAC. Saving deletes stored proxy password.")
                             : mode == "socks5"
                             ? desk.t("iOS 原生 SOCKS5 代理，支持远程解析与账密认证。", "Native iOS SOCKS5 proxy with optional auth.")
                             : desk.t("HTTP CONNECT 代理，支持粘贴完整 URI 自动拆分。", "HTTP CONNECT proxy with URI paste auto-split."))
                        .font(.footnote)
                        .foregroundStyle(palette.textSecondary)
                        .listRowBackground(palette.surface)
                    }
                    if isManual {
                        Section(desk.t("代理服务器", "Proxy server")) {
                            TextField(desk.t("主机（支持粘贴 URI）", "Host (or paste URI)"), text: $host)
                                .textInputAutocapitalization(.never)
                                .autocorrectionDisabled()
                                .onChange(of: host) { _, val in maybeSplitUri(val) }
                                .listRowBackground(palette.surface)
                            TextField(mode == "socks5" ? "1080" : "7890", text: $portText)
                                .keyboardType(.numberPad)
                                .listRowBackground(palette.surface)
                            TextField(desk.t("用户名（可选）", "Username (optional)"), text: $username)
                                .textInputAutocapitalization(.never)
                                .autocorrectionDisabled()
                                .listRowBackground(palette.surface)
                            HStack {
                                Group {
                                    if showPwd {
                                        TextField(keepSaved && desk.proxy.hasPassword ? desk.t("已保存（留空保留）", "Saved (blank keeps)") : desk.t("密码（可选）", "Password (optional)"), text: $password)
                                    } else {
                                        SecureField(keepSaved && desk.proxy.hasPassword ? desk.t("已保存（留空保留）", "Saved (blank keeps)") : desk.t("密码（可选）", "Password (optional)"), text: $password)
                                    }
                                }
                                .textInputAutocapitalization(.never)
                                .autocorrectionDisabled()
                                .onChange(of: password) { _, val in if !val.isEmpty { keepSaved = false } }
                                Button { showPwd.toggle() } label: {
                                    Image(systemName: showPwd ? "eye.slash" : "eye").foregroundStyle(palette.textSecondary)
                                }.buttonStyle(.plain)
                            }.listRowBackground(palette.surface)
                        }
                        Section(desk.t("连通性测试", "Connectivity test")) {
                            Button(action: runTest) {
                                HStack {
                                    if testing { ProgressView() } else { Image(systemName: "waveform.path.ecg") }
                                    Text(testing ? desk.t("测试中…", "Testing…") : desk.t("测试连接", "Test connection"))
                                }
                            }
                            .disabled(testing)
                            .listRowBackground(palette.surface)
                            if testedKey == draftKey, let res = testResult {
                                Label(
                                    res.controlOk ? desk.t("信令服务：通过 · \(res.controlMs) ms", "Signaling: OK · \(res.controlMs) ms")
                                                  : desk.t("信令服务：\(errorText(res.controlError))", "Signaling: \(errorText(res.controlError))"),
                                    systemImage: res.controlOk ? "checkmark.circle.fill" : "xmark.circle.fill"
                                )
                                .foregroundStyle(res.controlOk ? palette.success : palette.danger)
                                .listRowBackground(palette.surface)
                                Label(
                                    res.relayOk ? desk.t("中继隧道：通过 · \(res.relayMs) ms", "Relay: OK · \(res.relayMs) ms")
                                                : desk.t("中继隧道：\(errorText(res.relayError))", "Relay: \(errorText(res.relayError))"),
                                    systemImage: res.relayOk ? "checkmark.circle.fill" : "exclamationmark.triangle.fill"
                                )
                                .foregroundStyle(res.relayOk ? palette.success : Color.orange)
                                .listRowBackground(palette.surface)
                            }
                        }
                    }
                    if let localError {
                        Section {
                            Text(localError).foregroundStyle(palette.danger).listRowBackground(palette.surface)
                        }
                    }
                }
                .scrollContentBackground(.hidden)
            }
            .navigationTitle(desk.t("代理设置", "Proxy Settings"))
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button(desk.t("取消", "Cancel")) { dismiss() }
                }
                ToolbarItem(placement: .confirmationAction) {
                    Button(desk.t("保存", "Save")) {
                        if isManual && validate() == nil { return }
                        if desk.client.hasActiveSession() {
                            confirmReconnect = true
                        } else {
                            commitSave()
                        }
                    }
                    .disabled(!canSave)
                }
            }
            .alert(desk.t("确认切换代理？", "Switch proxy?"), isPresented: $confirmReconnect) {
                Button(desk.t("取消", "Cancel"), role: .cancel) {}
                Button(desk.t("断开并保存", "Disconnect & Save"), role: .destructive) { commitSave() }
            } message: {
                Text(desk.t("修改代理将断开当前远程会话/文件传输并重新连接。", "Saving disconnects active sessions and reconnects via the new proxy."))
            }
            .onAppear {
                mode = desk.proxy.mode
                host = desk.proxy.host
                portText = desk.proxy.port > 0 ? String(desk.proxy.port) : ""
                username = desk.proxy.username
                password = ""
                keepSaved = desk.proxy.hasPassword
            }
        }
    }
}

private struct TransferView: UIViewControllerRepresentable {
    let desk: Desk
    func makeUIViewController(context: Context) -> UIViewController {
        desk.client.filesView(peer: desk.filePeer ?? "") { [weak desk] in desk?.filePeer = nil }
    }
    func updateUIViewController(_ controller: UIViewController, context: Context) {}
}

private struct SliderCaptchaSheet: View {
    @ObservedObject var desk: Desk
    @Environment(\.colorScheme) private var scheme
    @State private var dragX: CGFloat = 0
    @State private var dragStart: Date?
    @State private var trail: [String] = []
    @State private var lastChallengeId: String = ""

    private func decodeImage(_ b64: String) -> UIImage? {
        guard let data = Data(base64Encoded: b64) else { return nil }
        return UIImage(data: data)
    }

    var body: some View {
        let palette = AnkiPalette.resolve(scheme)
        NavigationStack {
            VStack(spacing: 16) {
                if let ch = desk.account.captcha,
                   let bg = decodeImage(ch.bgPng),
                   let piece = decodeImage(ch.piecePng) {
                    let stageW: CGFloat = 300
                    let stageH: CGFloat = stageW * CGFloat(ch.height) / CGFloat(max(1, ch.width))
                    let piecePx: CGFloat = stageW * CGFloat(ch.pieceSize) / CGFloat(max(1, ch.width))
                    let maxX = max(1, stageW - piecePx)
                    let maxLogicalX = max(1, Int(ch.width) - Int(ch.pieceSize))
                    let thumbW: CGFloat = 44
                    let maxThumbX = max(1, stageW - thumbW)
                    let frac = min(1, max(0, dragX / maxThumbX))
                    let offsetY = stageH * CGFloat(ch.y) / CGFloat(max(1, ch.height))

                    ZStack(alignment: .topLeading) {
                        Image(uiImage: bg)
                            .resizable()
                            .frame(width: stageW, height: stageH)
                        Image(uiImage: piece)
                            .resizable()
                            .frame(width: piecePx, height: piecePx)
                            .offset(x: frac * maxX, y: offsetY)
                    }
                    .frame(width: stageW, height: stageH)
                    .clipShape(RoundedRectangle(cornerRadius: 10))
                    .overlay(RoundedRectangle(cornerRadius: 10).stroke(palette.border, lineWidth: 1))

                    ZStack(alignment: .leading) {
                        RoundedRectangle(cornerRadius: 10)
                            .fill(palette.surfaceInput)
                            .overlay(RoundedRectangle(cornerRadius: 10).stroke(palette.border, lineWidth: 1))
                        RoundedRectangle(cornerRadius: 10)
                            .fill(palette.primary.opacity(0.2))
                            .frame(width: min(stageW, dragX + thumbW * 0.5))
                        if dragX == 0 {
                            Text(desk.t("向右拖动滑块完成拼图", "Drag the slider to fit the puzzle"))
                                .font(.footnote)
                                .foregroundStyle(palette.textSecondary)
                                .frame(maxWidth: .infinity)
                                .padding(.leading, 32)
                        }
                        RoundedRectangle(cornerRadius: 9)
                            .fill(palette.primary)
                            .frame(width: thumbW, height: 42)
                            .overlay(Image(systemName: "arrow.right").foregroundStyle(palette.onPrimary))
                            .offset(x: dragX)
                            .gesture(
                                DragGesture(minimumDistance: 0)
                                    .onChanged { value in
                                        guard !desk.account.captchaLoading else { return }
                                        if dragStart == nil {
                                            dragStart = Date()
                                            trail = ["0,0,0"]
                                        }
                                        let clamped = min(maxThumbX, max(0, value.translation.width))
                                        dragX = clamped
                                        let dt = Int(max(0, Date().timeIntervalSince(dragStart!) * 1000))
                                        let logicalX = Int((clamped / maxThumbX) * CGFloat(maxLogicalX))
                                        let dy = Int(value.translation.height)
                                        if trail.count < 120 {
                                            trail.append("\(logicalX),\(dy),\(dt)")
                                        }
                                    }
                                    .onEnded { _ in
                                        guard !desk.account.captchaLoading, let start = dragStart else { return }
                                        let durationMs = Int64(max(0, Date().timeIntervalSince(start) * 1000))
                                        let logicalX = Int32((dragX / maxThumbX) * CGFloat(maxLogicalX))
                                        let csv = trail.joined(separator: ";")
                                        dragStart = nil
                                        desk.client.submitCaptcha(x: logicalX, durationMs: durationMs, trailCsv: csv)
                                    }
                            )
                    }
                    .frame(width: stageW, height: 44)
                    .onChange(of: ch.challengeId) { _, next in
                        if next != lastChallengeId {
                            lastChallengeId = next
                            dragX = 0
                            dragStart = nil
                            trail = []
                        }
                    }
                } else {
                    ProgressView(desk.t("正在加载拼图…", "Loading puzzle…"))
                        .frame(width: 300, height: 150)
                }

                if let err = desk.account.captchaError {
                    Text(err).font(.callout).foregroundStyle(palette.danger)
                }

                HStack(spacing: 12) {
                    Button {
                        dragX = 0
                        dragStart = nil
                        trail = []
                        desk.client.refreshCaptcha()
                    } label: {
                        Label(desk.t("换一张", "Refresh"), systemImage: "arrow.clockwise")
                            .frame(maxWidth: .infinity, minHeight: 40)
                    }
                    .buttonStyle(.bordered)
                    .disabled(desk.account.captchaLoading)

                    Button(desk.t("取消", "Cancel")) {
                        desk.client.dismissCaptcha()
                    }
                    .buttonStyle(.bordered)
                    .frame(minHeight: 40)
                }
                .frame(width: 300)
            }
            .padding(20)
            .navigationTitle(desk.t("完成安全验证", "Security verification"))
            .navigationBarTitleDisplayMode(.inline)
        }
    }
}
