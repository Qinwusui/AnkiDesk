import Foundation
import WebRTC
extension AppleMedia {
    func sendPattern() {
        guard let peer = testPeer else { fatalError("No loopback sender") }
        let source = Self.factory.videoSource()
        let capture = RTCVideoCapturer(delegate: source)
        let track = Self.factory.videoTrack(with: source, trackId: "display-0")
        precondition(peer.pc.add(track, streamIds: ["test"]) != nil)
        let timer = DispatchSource.makeTimerSource(queue: DispatchQueue.global())
        timer.schedule(deadline: .now(), repeating: .milliseconds(100))
        timer.setEventHandler {
            var pixel: CVPixelBuffer?
            let format = kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange
            guard CVPixelBufferCreate(nil, 320, 180, format, nil, &pixel) == kCVReturnSuccess, let pixel else { return }
            CVPixelBufferLockBaseAddress(pixel, [])
            for i in 0..<2 {
                memset(CVPixelBufferGetBaseAddressOfPlane(pixel, i), 128, CVPixelBufferGetHeightOfPlane(pixel, i) * CVPixelBufferGetBytesPerRowOfPlane(pixel, i))
            }
            CVPixelBufferUnlockBaseAddress(pixel, [])
            let frame = RTCVideoFrame(buffer: RTCCVPixelBuffer(pixelBuffer: pixel), rotation: ._0,
                                      timeStampNs: Int64(DispatchTime.now().uptimeNanoseconds))
            source.capturer(capture, didCapture: frame)
        }
        timer.resume()
        DispatchQueue.main.asyncAfter(deadline: .now() + 20) { timer.cancel() }
    }
}
