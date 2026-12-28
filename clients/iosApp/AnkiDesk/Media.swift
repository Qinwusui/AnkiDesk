import AnkiDeskApp
import Darwin
import Network
import Security
import UniformTypeIdentifiers
import WebRTC

private func buildProxyConfiguration(mode: String, host: String, port: Int, username: String, password: String) -> ProxyConfiguration? {
    guard mode == "http" || mode == "socks5", !host.isEmpty, let nwPort = NWEndpoint.Port(rawValue: UInt16(clamping: port)), port >= 1 && port <= 65535 else {
        return nil
    }
    let endpoint = NWEndpoint.hostPort(host: .init(host), port: nwPort)
    var proxy: ProxyConfiguration
    if mode == "socks5" {
        proxy = ProxyConfiguration(socksv5Proxy: endpoint)
    } else {
        proxy = ProxyConfiguration(httpCONNECTProxy: endpoint)
    }
    proxy.allowFailover = false
    if !username.isEmpty || !password.isEmpty {
        proxy.applyCredential(username: username, password: password)
    }
    return proxy
}

private func parseTurnTlsOrigin(_ url: String) -> (String, UInt16)? {
    guard url.hasPrefix("turns:"), url.hasSuffix("?transport=tcp") else { return nil }
    let inner = url.dropFirst("turns:".count).dropLast("?transport=tcp".count)
    guard let colon = inner.lastIndex(of: ":") else { return nil }
    let host = String(inner[..<colon])
    guard !host.isEmpty, host.utf8.count <= 253,
          host.utf8.allSatisfy({ (65...90).contains($0) || (97...122).contains($0) || (48...57).contains($0) || $0 == 45 || $0 == 46 }),
          let port = UInt16(inner[inner.index(after: colon)...]), port > 0 else { return nil }
    return (host, port)
}

final class TurnTlsBridge {
    private let listenFd: Int32
    private let queue = DispatchQueue(label: "AnkiDesk.TurnTlsBridge", attributes: .concurrent)
    private let lock = NSLock()
    private var closed = false
    private var connections = [NWConnection]()
    private var sockets = Set<Int32>()
    let localPort: UInt16
    private let targetHost: String
    private let targetPort: UInt16
    private let proxyConfig: ProxyConfiguration?
    private let directOnly: Bool

    init?(host: String, port: UInt16, mode: String, proxyHost: String, proxyPort: Int, username: String, password: String) {
        guard ["direct", "system", "http", "socks5"].contains(mode),
              !["http", "socks5"].contains(mode) || buildProxyConfiguration(mode: mode, host: proxyHost, port: proxyPort, username: username, password: password) != nil else { return nil }
        self.targetHost = host
        self.targetPort = port
        self.directOnly = mode == "direct"
        self.proxyConfig = buildProxyConfiguration(mode: mode, host: proxyHost, port: proxyPort, username: username, password: password)

        let fd = Darwin.socket(AF_INET, SOCK_STREAM, 0)
        guard fd >= 0 else { return nil }
        var one: Int32 = 1
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, socklen_t(MemoryLayout<Int32>.size))
        var addr = sockaddr_in()
        addr.sin_len = UInt8(MemoryLayout<sockaddr_in>.size)
        addr.sin_family = sa_family_t(AF_INET)
        addr.sin_port = 0
        addr.sin_addr = in_addr(s_addr: UInt32(INADDR_LOOPBACK).bigEndian)
        let bound = withUnsafePointer(to: &addr) {
            $0.withMemoryRebound(to: sockaddr.self, capacity: 1) {
                Darwin.bind(fd, $0, socklen_t(MemoryLayout<sockaddr_in>.size))
            }
        }
        guard bound == 0, Darwin.listen(fd, 4) == 0 else {
            Darwin.close(fd)
            return nil
        }
        var len = socklen_t(MemoryLayout<sockaddr_in>.size)
        _ = withUnsafeMutablePointer(to: &addr) {
            $0.withMemoryRebound(to: sockaddr.self, capacity: 1) {
                Darwin.getsockname(fd, $0, &len)
            }
        }
        self.listenFd = fd
        self.localPort = UInt16(bigEndian: addr.sin_port)
        queue.async { [weak self] in self?.acceptLoop() }
    }

    private func acceptLoop() {
        while true {
            let cli = Darwin.accept(listenFd, nil, nil)
            if cli < 0 { break }
            let allowed = lock.withLock { () -> Bool in
                guard !closed, sockets.count < 4 else { return false }
                sockets.insert(cli)
                return true
            }
            if !allowed {
                Darwin.close(cli)
                continue
            }
            queue.async { [weak self] in self?.serve(clientFd: cli) }
        }
    }

    private func serve(clientFd: Int32) {
        var header = [UInt8](repeating: 0, count: 20)
        var got = 0
        while got < 20 {
            let n = header.withUnsafeMutableBytes { buf in
                Darwin.recv(clientFd, buf.baseAddress!.advanced(by: got), 20 - got, 0)
            }
            if n <= 0 {
                closeSocket(clientFd)
                return
            }
            got += n
        }
        // Only a TURN Allocate request with magic cookie 0x2112a442 may open the tunnel.
        guard header[0] == 0x00, header[1] == 0x03, (header[3] & 3) == 0,
              header[4] == 0x21, header[5] == 0x12, header[6] == 0xa4, header[7] == 0x42 else {
            closeSocket(clientFd)
            return
        }
        let tlsOpts = NWProtocolTLS.Options()
        sec_protocol_options_set_tls_server_name(tlsOpts.securityProtocolOptions, targetHost)
        sec_protocol_options_add_tls_application_protocol(tlsOpts.securityProtocolOptions, "stun.turn")
        let tcpOpts = NWProtocolTCP.Options()
        tcpOpts.noDelay = true
        tcpOpts.connectionTimeout = 7
        let params = NWParameters(tls: tlsOpts, tcp: tcpOpts)
        if let proxyConfig {
            let ctx = NWParameters.PrivacyContext(description: "AnkiDeskTurnProxy")
            ctx.proxyConfigurations = [proxyConfig]
            params.setPrivacyContext(ctx)
        } else if directOnly {
            let ctx = NWParameters.PrivacyContext(description: "AnkiDeskTurnDirect")
            ctx.proxyConfigurations = []
            params.setPrivacyContext(ctx)
        }
        guard let nwPort = NWEndpoint.Port(rawValue: targetPort) else {
            closeSocket(clientFd)
            return
        }
        let conn = NWConnection(host: .init(targetHost), port: nwPort, using: params)
        let active = lock.withLock { () -> Bool in
            if closed { return false }
            connections.append(conn)
            return true
        }
        guard active else {
            closeSocket(clientFd)
            return
        }
        conn.stateUpdateHandler = { [weak self] st in
            switch st {
            case .ready:
                conn.send(content: Data(header), completion: .contentProcessed { err in
                    if err != nil {
                        conn.cancel()
                        self?.closeSocket(clientFd)
                        return
                    }
                    self?.pumpClientToRemote(fd: clientFd, conn: conn)
                    self?.pumpRemoteToClient(fd: clientFd, conn: conn)
                })
            case .failed, .cancelled:
                self?.closeSocket(clientFd)
            default:
                break
            }
        }
        conn.start(queue: queue)
    }

    private func pumpClientToRemote(fd: Int32, conn: NWConnection) {
        queue.async { [weak self] in
            var buf = [UInt8](repeating: 0, count: 16384)
            while let self, !self.isClosed {
                let n = Darwin.recv(fd, &buf, buf.count, 0)
                if n <= 0 { break }
                let data = Data(buf.prefix(n))
                let sem = DispatchSemaphore(value: 0)
                var failed = false
                conn.send(content: data, completion: .contentProcessed { err in
                    failed = err != nil
                    sem.signal()
                })
                sem.wait()
                if failed { break }
            }
            conn.cancel()
            self?.closeSocket(fd)
        }
    }

    private func pumpRemoteToClient(fd: Int32, conn: NWConnection) {
        conn.receive(minimumIncompleteLength: 1, maximumLength: 32768) { [weak self] data, _, isComplete, error in
            guard let self, !self.isClosed else { return }
            if let data, !data.isEmpty {
                var off = 0
                let bytes = [UInt8](data)
                while off < bytes.count {
                    let n = bytes.withUnsafeBytes { raw in
                        Darwin.send(fd, raw.baseAddress!.advanced(by: off), bytes.count - off, 0)
                    }
                    if n <= 0 {
                        conn.cancel()
                        self.closeSocket(fd)
                        return
                    }
                    off += n
                }
            }
            if isComplete || error != nil {
                conn.cancel()
                self.closeSocket(fd)
                return
            }
            self.pumpRemoteToClient(fd: fd, conn: conn)
        }
    }

    private var isClosed: Bool { lock.withLock { closed } }

    private func closeSocket(_ fd: Int32) {
        let removed = lock.withLock { sockets.remove(fd) != nil }
        if removed { Darwin.close(fd) }
    }

    func close() {
        let (conns, fds) = lock.withLock { () -> ([NWConnection], [Int32]) in
            closed = true
            let c = connections
            let s = Array(sockets)
            connections.removeAll()
            sockets.removeAll()
            return (c, s)
        }
        Darwin.shutdown(listenFd, SHUT_RDWR)
        Darwin.close(listenFd)
        conns.forEach { $0.cancel() }
        fds.forEach { Darwin.close($0) }
    }
}

final class AppleMedia: NSObject, IosMedia {
    private let monitor = NWPathMonitor()
    private var picker: PickerDelegate?
    #if ANKIDESK_LOOPBACK && targetEnvironment(simulator)
    weak var testPeer: Peer?
    #endif
    override init() {
        super.init()
        monitor.start(queue: DispatchQueue(label: "AnkiDesk.network"))
    }
    deinit { monitor.cancel() }
    static let factory: RTCPeerConnectionFactory = {
        RTCInitializeSSL()
        return RTCPeerConnectionFactory(encoderFactory: RTCDefaultVideoEncoderFactory(),
                                        decoderFactory: RTCDefaultVideoDecoderFactory())
    }()

    func configureSession(config: URLSessionConfiguration, mode: String, host: String, port: Int32, username: String, password: String) {
        if mode == "direct" {
            config.proxyConfigurations = []
            config.connectionProxyDictionary = [:]
        } else if let proxy = buildProxyConfiguration(mode: mode, host: host, port: Int(port), username: username, password: password) {
            config.proxyConfigurations = [proxy]
        }
    }

    func probeTurnTls(
        host: String,
        port: Int32,
        mode: String,
        proxyHost: String,
        proxyPort: Int32,
        username: String,
        password: String,
        timeoutMs: Int32,
        completion: @escaping (KotlinBoolean, KotlinLong, String?) -> Void
    ) {
        guard ["direct", "system", "http", "socks5"].contains(mode),
              !["http", "socks5"].contains(mode) || buildProxyConfiguration(mode: mode, host: proxyHost, port: Int(proxyPort), username: username, password: password) != nil,
              let nwPort = NWEndpoint.Port(rawValue: UInt16(clamping: port)), port >= 1 && port <= 65535 else {
            completion(KotlinBoolean(bool: false), KotlinLong(value: 0), "invalid-proxy")
            return
        }
        let tlsOpts = NWProtocolTLS.Options()
        sec_protocol_options_set_tls_server_name(tlsOpts.securityProtocolOptions, host)
        sec_protocol_options_add_tls_application_protocol(tlsOpts.securityProtocolOptions, "stun.turn")
        let params = NWParameters(tls: tlsOpts, tcp: NWProtocolTCP.Options())
        if let proxy = buildProxyConfiguration(mode: mode, host: proxyHost, port: Int(proxyPort), username: username, password: password) {
            let ctx = NWParameters.PrivacyContext(description: "AnkiDeskProbeProxy")
            ctx.proxyConfigurations = [proxy]
            params.setPrivacyContext(ctx)
        } else if mode == "direct" {
            let ctx = NWParameters.PrivacyContext(description: "AnkiDeskProbeDirect")
            ctx.proxyConfigurations = []
            params.setPrivacyContext(ctx)
        }
        let q = DispatchQueue(label: "AnkiDesk.ProxyProbe")
        let conn = NWConnection(host: .init(host), port: nwPort, using: params)
        let started = DispatchTime.now().uptimeNanoseconds
        let finishLock = NSLock()
        var finished = false
        let finish: (Bool, String?) -> Void = { ok, err in
            let first = finishLock.withLock { () -> Bool in
                if finished { return false }
                finished = true
                return true
            }
            guard first else { return }
            let elapsed = Int64((DispatchTime.now().uptimeNanoseconds - started) / 1_000_000)
            conn.cancel()
            DispatchQueue.main.async {
                completion(KotlinBoolean(bool: ok), KotlinLong(value: max(0, elapsed)), err)
            }
        }
        conn.stateUpdateHandler = { state in
            switch state {
            case .ready:
                finish(true, nil)
            case .failed:
                finish(false, "relay-unreachable")
            default:
                break
            }
        }
        conn.start(queue: q)
        q.asyncAfter(deadline: .now() + .milliseconds(Int(max(500, timeoutMs)))) {
            finish(false, "relay-timeout")
        }
    }

    func connect(
        ice: [IosIce],
        relay: Bool,
        proxyMode: String,
        proxyHost: String,
        proxyPort: Int32,
        proxyUser: String,
        proxyPass: String,
        events: IosPeerEvents
    ) -> IosPeer? {
        guard ["direct", "system", "http", "socks5"].contains(proxyMode) else { return nil }
        let config = RTCConfiguration()
        config.sdpSemantics = .unifiedPlan
        config.bundlePolicy = .maxBundle
        let hasTurn: ([IosIce]) -> Bool = { servers in
            servers.contains { $0.urls.contains { $0.lowercased().hasPrefix("turn:") || $0.lowercased().hasPrefix("turns:") } }
        }
        let needsBridge: ([IosIce]) -> Bool = { servers in
            (proxyMode != "direct" && hasTurn(servers)) ||
                (relay && servers.count == 1 && servers[0].urls.count == 1 && servers[0].urls[0].hasPrefix("turns:"))
        }
        // Manual proxy sessions require a granted TLS relay. Failure must not
        // send public TURN URLs or direct candidates through native WebRTC.
        if ["http", "socks5"].contains(proxyMode) && !hasTurn(ice) { return nil }
        let candidate = ice.compactMap { srv in
            srv.urls.first(where: { parseTurnTlsOrigin($0) != nil }).map { (srv, $0) }
        }.first
        var bridge: TurnTlsBridge?
        let origin = candidate.flatMap { parseTurnTlsOrigin($0.1) }
        if needsBridge(ice) {
            guard let origin, let created = TurnTlsBridge(
                host: origin.0, port: origin.1, mode: proxyMode,
                proxyHost: proxyHost, proxyPort: Int(proxyPort), username: proxyUser, password: proxyPass
            ) else { return nil }
            bridge = created
        }
        let activeBridge = bridge
        let convert: ([IosIce]) -> [RTCIceServer]? = { servers in
            guard needsBridge(servers) == (activeBridge != nil) else { return nil }
            if let activeBridge {
                guard let origin, let server = servers.first(where: { srv in
                    srv.urls.contains { url in
                        guard let updated = parseTurnTlsOrigin(url) else { return false }
                        return updated.0 == origin.0 && updated.1 == origin.1
                    }
                }) else { return nil }
                return [RTCIceServer(urlStrings: ["turn:127.0.0.1:\(activeBridge.localPort)?transport=tcp"], username: server.user, credential: server.credential)]
            }
            return servers.map { RTCIceServer(urlStrings: $0.urls, username: $0.user, credential: $0.credential) }
        }
        guard let servers = convert(ice) else { bridge?.close(); return nil }
        config.iceTransportPolicy = relay || bridge != nil ? .relay : .all
        config.iceServers = servers
        guard let peer = Peer(factory: Self.factory, config: config, events: events, bridge: bridge, convertIce: convert) else {
            bridge?.close()
            return nil
        }
        #if ANKIDESK_LOOPBACK && targetEnvironment(simulator)
        testPeer = peer
        #endif
        return peer
    }

    private func query(_ key: String) -> [String: Any] {
        [kSecClass as String: kSecClassGenericPassword,
         kSecAttrService as String: "io.github.ankidesk.connections", kSecAttrAccount as String: key]
    }

    func readSecret(key: String) -> String? {
        var q = query(key)
        q[kSecReturnData as String] = true
        var item: CFTypeRef?
        guard SecItemCopyMatching(q as CFDictionary, &item) == errSecSuccess, let data = item as? Data else { return nil }
        return String(data: data, encoding: .utf8)
    }

    func saveSecret(key: String, value: String?) {
        var q = query(key)
        guard let value else { SecItemDelete(q as CFDictionary); return }
        let attrs: [String: Any] = [kSecValueData as String: Data(value.utf8),
                                    kSecAttrAccessible as String: kSecAttrAccessibleWhenUnlockedThisDeviceOnly]
        if SecItemUpdate(q as CFDictionary, attrs as CFDictionary) == errSecItemNotFound {
            q.merge(attrs) { _, new in new }
            SecItemAdd(q as CFDictionary, nil)
        }
    }
}

final class Peer: NSObject, IosPeer, RTCPeerConnectionDelegate {
    let pc: RTCPeerConnection
    private let constraints = RTCMediaConstraints(mandatoryConstraints: nil, optionalConstraints: nil)
    private weak var events: IosPeerEvents?
    private let lock = NSLock()
    private var pipes = [Pipe]()
    private var tracks = [String: Video]()
    private var closed = false
    private let relay: Bool
    private let bridge: TurnTlsBridge?
    private let convertIce: (([IosIce]) -> [RTCIceServer]?)?
    private var selectedRelay: Bool
    private var selectedPairIds = Set<String>()
    private var rotationBaseline: Set<String>?

    init?(factory: RTCPeerConnectionFactory, config: RTCConfiguration, events: IosPeerEvents, bridge: TurnTlsBridge? = nil,
          convertIce: (([IosIce]) -> [RTCIceServer]?)? = nil) {
        guard let connection = factory.peerConnection(with: config, constraints: constraints, delegate: nil) else { return nil }
        pc = connection
        self.events = events
        self.bridge = bridge
        relay = config.iceTransportPolicy == .relay
        selectedRelay = relay
        self.convertIce = convertIce
        super.init()
        pc.delegate = self
    }

    func describe(offer: Bool, result: @escaping (String?) -> Void) {
        let done: (RTCSessionDescription?, Error?) -> Void = { sdp, error in result(error == nil ? sdp?.sdp : nil) }
        if offer { pc.offer(for: constraints, completionHandler: done) }
        else { pc.answer(for: constraints, completionHandler: done) }
    }

    func applySdp(local: Bool, offer: Bool, sdp: String, result: @escaping (KotlinBoolean) -> Void) {
        guard applyRelayVideoLimit() else {
            close()
            result(KotlinBoolean(bool: false))
            return
        }
        let description = RTCSessionDescription(type: offer ? .offer : .answer, sdp: sdp)
        let done: (Error?) -> Void = { [weak self] error in
            if error == nil && !local {
                self?.pc.transceivers.forEach { self?.attach($0) }
            }
            let limited = self?.applyRelayVideoLimit() ?? false
            if !limited { self?.close() }
            result(KotlinBoolean(bool: error == nil && limited))
        }
        if local { pc.setLocalDescription(description, completionHandler: done) }
        else { pc.setRemoteDescription(description, completionHandler: done) }
    }

    func candidate(sdp: String, mid: String, index: Int32) {
        pc.add(RTCIceCandidate(sdp: sdp, sdpMLineIndex: index, sdpMid: mid)) { _ in }
    }

    func updateRelayServers(ice: [IosIce]) -> Bool {
        lock.withLock {
            guard !closed, relay, rotationBaseline == nil, !selectedPairIds.isEmpty,
                  ice.contains(where: { $0.urls.contains { $0.lowercased().hasPrefix("turn:") || $0.lowercased().hasPrefix("turns:") } }),
                  let servers = convertIce?(ice), applyRelayVideoLimit() else { return false }
            let config = pc.configuration
            config.iceServers = servers
            guard pc.setConfiguration(config) else { return false }
            rotationBaseline = selectedPairIds
            pc.restartIce()
            return true
        }
    }

    private func applyRelayVideoLimit() -> Bool {
        guard relay else { return true }
        let senders = pc.senders.filter { $0.track?.kind == "video" }
        let counts = senders.map { $0.parameters.encodings.count }
        guard !counts.isEmpty else { return true }
        let total = counts.reduce(0, +)
        guard counts.allSatisfy({ $0 > 0 }), total <= 5_000_000 else { return false }
        let limit = 5_000_000 / total
        for sender in senders {
            let params = sender.parameters
            for encoding in params.encodings {
                encoding.minBitrateBps = nil
                encoding.maxBitrateBps = NSNumber(value: limit)
            }
            sender.parameters = params
            // The ObjC setter returns void. Read back and fail if rejected.
            let applied = sender.parameters.encodings
            guard applied.count == params.encodings.count,
                  applied.allSatisfy({ $0.maxBitrateBps?.intValue == limit }) else { return false }
        }
        return true
    }

    func latency(result: @escaping (KotlinInt) -> Void) {
        pc.statistics { [weak self] report in
            let stats = report.statistics
            let pairIds = Set(stats.values.filter { $0.type == "transport" }.compactMap {
                $0.values["selectedCandidatePairId"] as? String
            })
            let pairs = pairIds.compactMap { stats[$0] }
            let seconds = pairs.compactMap { ($0.values["currentRoundTripTime"] as? NSNumber)?.doubleValue }.first ?? -1
            if let self, !self.lock.withLock({ self.closed }), self.pc.connectionState == .connected, !pairs.isEmpty {
                let types = pairs.flatMap { pair in
                    ["localCandidateId", "remoteCandidateId"].map { key -> String? in
                        guard let id = pair.values[key] as? String else { return nil }
                        return stats[id]?.values["candidateType"] as? String
                    }
                }
                let relayed = types.contains("relay") ||
                    (types.contains(where: { $0 == nil }) && self.lock.withLock { self.selectedRelay })
                let stream = stats.values.first { $0.type == "inbound-rtp" && $0.values["kind"] as? String == "video" }
                let codec = (stream?.values["codecId"] as? String).flatMap { stats[$0]?.values["mimeType"] as? String }
                let reportRoute = self.lock.withLock { () -> Bool in
                    self.selectedPairIds = pairIds
                    if let baseline = self.rotationBaseline {
                        // Never acknowledge rotation from the previous allocation's stats.
                        guard pairIds.isDisjoint(with: baseline), !types.contains(where: { $0 == nil }) else { return false }
                        self.rotationBaseline = nil
                    }
                    self.selectedRelay = relayed
                    return !self.closed
                }
                if reportRoute {
                    self.events?.state(name: "Connected", relay: relayed, codec: codec?.components(separatedBy: "/").last ?? "")
                }
            }
            result(KotlinInt(int: (0...3600).contains(seconds) ? Int32((seconds * 1000).rounded()) : -1))
        }
    }

    private func wrap(_ raw: RTCDataChannel) -> Pipe? {
        let pipe = Pipe(raw)
        return lock.withLock {
            guard !closed && pipes.count < 8 else { return nil }
            pipes.append(pipe)
            return pipe
        }
    }

    func channel(name: String, ordered: Bool, retries: Int32) -> IosPipe? {
        let config = RTCDataChannelConfiguration()
        config.isOrdered = ordered
        if retries >= 0 { config.maxRetransmits = retries }
        return pc.dataChannel(forLabel: name, configuration: config).flatMap(wrap)
    }

    func close() {
        let (channels, videos) = lock.withLock {
            closed = true
            defer { pipes.removeAll(); tracks.removeAll() }
            return (pipes, Array(tracks.values))
        }
        pc.delegate = nil
        channels.forEach { $0.close() }
        videos.forEach { $0.releaseTrack() }
        pc.close()
        bridge?.close()
    }

    private func attach(_ transceiver: RTCRtpTransceiver) {
        let mid = transceiver.mid
        guard !mid.isEmpty, let track = transceiver.receiver.track as? RTCVideoTrack else { return }
        let video = lock.withLock { () -> Video? in
            guard !closed && tracks[mid] == nil else { return nil }
            let video = Video(track)
            tracks[mid] = video
            return video
        }
        if let video { events?.video(track: video, mid: mid) }
    }

    func peerConnection(_ peerConnection: RTCPeerConnection, didStartReceivingOn transceiver: RTCRtpTransceiver) { attach(transceiver) }
    func peerConnection(_ peerConnection: RTCPeerConnection, didChange newState: RTCPeerConnectionState) {
        let name: String
        switch newState {
        case .new: name = "New"
        case .connecting: name = "Connecting"
        case .connected: name = "Connected"
        case .disconnected: name = "Disconnected"
        case .failed: name = "Failed"
        case .closed: name = "Closed"
        @unknown default: return
        }
        if newState != .connected || lock.withLock({ rotationBaseline == nil }) {
            events?.state(name: name, relay: lock.withLock { selectedRelay }, codec: "")
        }
        if newState == .connected { latency { _ in } }
    }
    func peerConnection(_ peerConnection: RTCPeerConnection, didGenerate candidate: RTCIceCandidate) {
        events?.ice(sdp: candidate.sdp, mid: candidate.sdpMid ?? "", index: candidate.sdpMLineIndex)
    }
    func peerConnection(_ peerConnection: RTCPeerConnection, didOpen dataChannel: RTCDataChannel) {
        if let pipe = wrap(dataChannel) { events?.incoming(pipe: pipe) } else { dataChannel.close() }
    }
    func peerConnectionShouldNegotiate(_ peerConnection: RTCPeerConnection) {}
    func peerConnection(_ peerConnection: RTCPeerConnection, didChange stateChanged: RTCSignalingState) {}
    func peerConnection(_ peerConnection: RTCPeerConnection, didChange newState: RTCIceConnectionState) {}
    func peerConnection(_ peerConnection: RTCPeerConnection, didChange newState: RTCIceGatheringState) {}
    func peerConnection(_ peerConnection: RTCPeerConnection, didAdd stream: RTCMediaStream) {}
    func peerConnection(_ peerConnection: RTCPeerConnection, didRemove stream: RTCMediaStream) {}
    func peerConnection(_ peerConnection: RTCPeerConnection, didRemove candidates: [RTCIceCandidate]) {}
}

private final class Pipe: NSObject, IosPipe, RTCDataChannelDelegate {
    private let raw: RTCDataChannel
    private let lock = NSLock()
    private var listener: IosPipeEvents?
    private var notified = false
    init(_ raw: RTCDataChannel) { self.raw = raw }
    var label: String { raw.label }
    var buffered: Int64 { Int64(clamping: raw.bufferedAmount) }
    var opened: Bool { raw.readyState == .open }
    func observe(events: IosPipeEvents) {
        lock.withLock { listener = events }
        raw.delegate = self
        dataChannelDidChangeState(raw)
    }
    func send(packet: Data) -> Bool { opened && raw.sendData(RTCDataBuffer(data: packet, isBinary: true)) }
    func close() {
        raw.delegate = nil
        lock.withLock { listener = nil }
        raw.close()
    }
    func dataChannelDidChangeState(_ dataChannel: RTCDataChannel) {
        let state = dataChannel.readyState
        lock.withLock {
            if state == .open && !notified { notified = true; listener?.ready() }
            if state == .closed || state == .closing { listener?.stopped(); listener = nil }
        }
    }
    func dataChannel(_ dataChannel: RTCDataChannel, didReceiveMessageWith buffer: RTCDataBuffer) {
        let events = lock.withLock { listener }
        if buffer.isBinary { events?.receive(packet: buffer.data) } else { events?.stopped() }
    }
}

// The display switch protocol waits for a fresh decoded frame *before* mounting the view.
private final class Video: NSObject, IosVideo, RTCVideoRenderer {
    private let track: RTCVideoTrack
    private let lock = NSLock()
    private var count: Int32 = 0
    private var released = false
    private var size = CGSize.zero
    private var resize: ((KotlinInt, KotlinInt) -> Void)?
    private weak var surface: RTCMTLVideoView?
    private var latest: RTCVideoFrame?
    var frames: Int32 { lock.withLock { count } }
    init(_ track: RTCVideoTrack) { self.track = track; super.init(); track.add(self) }
    func view(resize: @escaping (KotlinInt, KotlinInt) -> Void) -> UIView {
        let view = RTCMTLVideoView(frame: .zero)
        view.isUserInteractionEnabled = false
        view.videoContentMode = .scaleAspectFit
        let (dimensions, frame) = lock.withLock {
            surface = view; self.resize = resize
            return (size, latest)
        }
        reportSize(dimensions)
        if let frame { view.renderFrame(frame) }
        return view
    }
    func setSize(_ size: CGSize) {
        guard size.width > 0, size.height > 0 else { return }
        lock.withLock { self.size = size }
        reportSize(size)
    }
    private func reportSize(_ size: CGSize) {
        guard size.width > 0, size.height > 0 else { return }
        DispatchQueue.main.async { [weak self] in
            guard let self else { return }
            let (view, callback) = self.lock.withLock { (self.surface, self.resize) }
            view?.setSize(size)
            callback?(KotlinInt(int: Int32(size.width)), KotlinInt(int: Int32(size.height)))
        }
    }
    func renderFrame(_ frame: RTCVideoFrame?) {
        guard let frame else { return }
        let view = lock.withLock { count &+= 1; latest = frame; return surface }
        view?.renderFrame(frame)
    }
    func detach(view: UIView) { lock.withLock { if view === surface { surface = nil; resize = nil } } }
    func releaseTrack() {
        guard lock.withLock({ if released { return false }; released = true; return true }) else { return }
        track.remove(self)
        lock.withLock { surface = nil; resize = nil; latest = nil }
    }
}

private final class PickerDelegate: NSObject, UIDocumentPickerDelegate {
    let finish: ([URL]) -> Void
    init(_ finish: @escaping ([URL]) -> Void) { self.finish = finish }
    func documentPicker(_ controller: UIDocumentPickerViewController, didPickDocumentsAt urls: [URL]) { finish(urls) }
    func documentPickerWasCancelled(_ controller: UIDocumentPickerViewController) { finish([]) }
}

extension AppleMedia {
    func freeBytes() -> Int64 {
        let values = try? URL.homeDirectory.resourceValues(forKeys: [.volumeAvailableCapacityForImportantUsageKey])
        return values?.volumeAvailableCapacityForImportantUsage ?? 0
    }
    func metered() -> Bool { monitor.currentPath.isExpensive || monitor.currentPath.isConstrained }

    private func presenter() -> UIViewController? {
        let scene = UIApplication.shared.connectedScenes.compactMap { $0 as? UIWindowScene }.first { $0.activationState == .foregroundActive }
        var top = scene?.keyWindow?.rootViewController
        while let next = top?.presentedViewController { top = next }
        return top
    }
    private func directory(_ namespace: String) -> URL? {
        guard namespace.count == 64, namespace.allSatisfy(\.isHexDigit) else { return nil }
        return URL.applicationSupportDirectory.appending(path: "AnkiDeskFiles/\(namespace)", directoryHint: .isDirectory)
    }

    // Snapshot the user-selected sources before queuing. No security-scoped URL or absolute
    // container path is persisted, and a retry cannot silently reopen a different document.
    private func stage(_ urls: [URL], in root: URL, result: @escaping ([String]) -> Void) {
        guard !urls.isEmpty else { return }
        DispatchQueue.global(qos: .utility).async {
            let fm = FileManager.default
            var copies: [String] = []
            var batches: [URL] = []
            do {
                for url in urls {
                    guard url.isFileURL, !url.lastPathComponent.isEmpty else { throw CocoaError(.fileReadUnsupportedScheme) }
                    let scoped = url.startAccessingSecurityScopedResource()
                    defer { if scoped { url.stopAccessingSecurityScopedResource() } }
                    let id = UUID().uuidString
                    var batch = root.appending(path: "Outbox/\(id)", directoryHint: .isDirectory)
                    try fm.createDirectory(at: batch, withIntermediateDirectories: true)
                    batches.append(batch)
                    var attributes = URLResourceValues(); attributes.isExcludedFromBackup = true
                    try batch.setResourceValues(attributes)
                    let destination = batch.appendingPathComponent(url.lastPathComponent)
                    var coordination: NSError?
                    var failure: Error?
                    NSFileCoordinator().coordinate(readingItemAt: url, options: [], error: &coordination) { local in
                        do { try fm.copyItem(at: local, to: destination) } catch { failure = error }
                    }
                    if let error = coordination ?? failure { throw error }
                    copies.append(id + "/" + url.lastPathComponent)
                }
                let staged = copies
                DispatchQueue.main.async { result(staged) }
            } catch {
                for batch in batches { try? fm.removeItem(at: batch) }
                DispatchQueue.main.async {
                    let alert = UIAlertController(title: "AnkiDesk", message: error.localizedDescription, preferredStyle: .alert)
                    alert.addAction(UIAlertAction(title: "OK", style: .default))
                    self.presenter()?.present(alert, animated: true)
                }
            }
        }
    }
    func pick(folder: Bool, namespace: String, result: @escaping ([String]) -> Void) {
        guard let root = directory(namespace), let controller = presenter() else { return }
        let view = UIDocumentPickerViewController(forOpeningContentTypes: folder ? [.folder] : [.item], asCopy: false)
        view.allowsMultipleSelection = true
        picker = PickerDelegate { [weak self] urls in
            self?.picker = nil
            self?.stage(urls, in: root, result: result)
        }
        view.delegate = picker
        controller.present(view, animated: true)
    }
    func paste(namespace: String, result: @escaping ([String]) -> Void) -> Bool {
        guard let root = directory(namespace), let urls = UIPasteboard.general.urls, !urls.isEmpty,
              urls.allSatisfy({ $0.isFileURL && $0.standardizedFileURL.path.hasPrefix(root.appending(path: "Inbox").path + "/") }) else { return false }
        stage(urls, in: root, result: result)
        return true
    }
    func share(namespace: String, ref: String, copy: Bool) -> Bool {
        guard let root = directory(namespace), ref.hasPrefix("Inbox/"), let controller = presenter() else { return false }
        let url = root.appending(path: ref).resolvingSymlinksInPath()
        guard url.path.hasPrefix(root.appending(path: "Inbox").resolvingSymlinksInPath().path + "/"),
              FileManager.default.fileExists(atPath: url.path) else { return false }
        if copy { UIPasteboard.general.url = url; return true }
        let sheet = UIActivityViewController(activityItems: [url], applicationActivities: nil)
        sheet.popoverPresentationController?.sourceView = controller.view
        sheet.popoverPresentationController?.sourceRect = CGRect(x: controller.view.bounds.midX, y: controller.view.bounds.midY, width: 1, height: 1)
        controller.present(sheet, animated: true)
        return true
    }
}
