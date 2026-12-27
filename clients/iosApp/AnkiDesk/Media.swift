import AnkiDeskApp
import Security
import WebRTC
import Network
import UniformTypeIdentifiers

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

    func connect(ice: [IosIce], relay: Bool, events: IosPeerEvents) -> IosPeer? {
        let config = RTCConfiguration()
        config.sdpSemantics = .unifiedPlan
        config.bundlePolicy = .maxBundle
        config.iceTransportPolicy = relay ? .relay : .all
        config.iceServers = ice.map { RTCIceServer(urlStrings: $0.urls, username: $0.user, credential: $0.credential) }
        let peer = Peer(factory: Self.factory, config: config, events: events)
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

    init?(factory: RTCPeerConnectionFactory, config: RTCConfiguration, events: IosPeerEvents) {
        guard let connection = factory.peerConnection(with: config, constraints: constraints, delegate: nil) else { return nil }
        pc = connection
        self.events = events
        relay = config.iceTransportPolicy == .relay
        super.init()
        pc.delegate = self
    }

    func describe(offer: Bool, result: @escaping (String?) -> Void) {
        let done: (RTCSessionDescription?, Error?) -> Void = { sdp, error in result(error == nil ? sdp?.sdp : nil) }
        if offer { pc.offer(for: constraints, completionHandler: done) }
        else { pc.answer(for: constraints, completionHandler: done) }
    }

    func applySdp(local: Bool, offer: Bool, sdp: String, result: @escaping (KotlinBoolean) -> Void) {
        let description = RTCSessionDescription(type: offer ? .offer : .answer, sdp: sdp)
        let done: (Error?) -> Void = { [weak self] error in
            if error == nil && !local {
                self?.pc.transceivers.forEach { self?.attach($0) }
            }
            result(KotlinBoolean(bool: error == nil))
        }
        if local { pc.setLocalDescription(description, completionHandler: done) }
        else { pc.setRemoteDescription(description, completionHandler: done) }
    }

    func candidate(sdp: String, mid: String, index: Int32) {
        pc.add(RTCIceCandidate(sdp: sdp, sdpMLineIndex: index, sdpMid: mid)) { _ in }
    }

    func latency(result: @escaping (KotlinInt) -> Void) {
        pc.statistics { [weak self] report in
            let stats = report.statistics
            let transport = stats.values.first { $0.type == "transport" && $0.values["selectedCandidatePairId"] != nil }
            let pair = (transport?.values["selectedCandidatePairId"] as? String).flatMap { stats[$0] }
            let seconds = (pair?.values["currentRoundTripTime"] as? NSNumber)?.doubleValue ?? -1
            if let self, let pair {
                let relayed = ["localCandidateId", "remoteCandidateId"].contains { key in
                    guard let id = pair.values[key] as? String else { return false }
                    return stats[id]?.values["candidateType"] as? String == "relay"
                }
                let stream = stats.values.first { $0.type == "inbound-rtp" && $0.values["kind"] as? String == "video" }
                let codec = (stream?.values["codecId"] as? String).flatMap { stats[$0]?.values["mimeType"] as? String }
                self.events?.state(name: "Connected", relay: relayed, codec: codec?.components(separatedBy: "/").last ?? "")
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
        events?.state(name: name, relay: relay, codec: "")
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
