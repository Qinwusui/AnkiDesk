import AnkiDeskApp
import Foundation

let args = CommandLine.arguments
if args.count == 3, let port = Int32(args[1]), (1024...65535).contains(port) {
    AccountProbeKt.accountProbe(port: port, codeFile: args[2]) { result in
        print("CHECK:" + result)
        fflush(stdout)
        if result == "PASS" { exit(0) }
        if result.hasPrefix("FAIL:") { exit(1) }
    }
} else if args.count == 1 {
    let media = AppleMedia()
    LoopbackKt.runLoopback(media: media, video: { media.sendPattern() }) { result in
        print(result)
        exit(result == "PASS" ? 0 : 1)
    }
} else { exit(64) }
DispatchQueue.main.asyncAfter(deadline: .now() + 30) { exit(2) }
RunLoop.main.run()
