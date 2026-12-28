#pragma once
#include "../session/exchange.hpp"
#if !defined(AD_PATTERN_ONLY) || defined(AD_CLIPBOARD_IMAGE_TEST)
#ifdef __APPLE__
#include "clipboard_mac.hpp"
#else
#include "clipboard_windows.hpp"
#endif
#endif
#ifdef AD_CLIPBOARD_IMAGE_TEST
#include "../tests/clipboard_image_fixture.hpp"
#endif
// Agent IPC sends decisions/metadata only. In particular, no clipboard text,
// image, file path, or event content is copied to the tray, Qt or a log.
namespace ad::exchange {
#ifdef AD_PATTERN_ONLY
inline Content localRead() {
#ifdef AD_CLIPBOARD_IMAGE_TEST
    if (image_fixture::enabled())
        return image_fixture::generated();
#endif
    const std::string s = "AnkiDesk · 仅测试 / 🙂\n";
    return {0, Bytes(s.begin(), s.end())};
}
inline bool localWrite(const Content &c) {
#ifdef AD_CLIPBOARD_IMAGE_TEST
    if (image_fixture::enabled())
        return image_fixture::verify(c);
#endif
    return c.kind == 0 && c.bytes == localRead().bytes;
}
#elif defined(__APPLE__)
#ifdef AD_TEST_PRIVATE_BOARD
inline NSPasteboard *localBoard() {
    static NSPasteboard *board = [NSPasteboard pasteboardWithUniqueName];
    return board;
}
#else
inline NSPasteboard *localBoard() { return NSPasteboard.generalPasteboard; }
#endif
inline Content localRead() {
    @autoreleasepool {
        auto board = localBoard();
        const auto revision = board.changeCount;
        if ([board.types containsObject:NSPasteboardTypeFileURL])
            return {};
        auto type = [board availableTypeFromArray:@[ NSPasteboardTypeString, NSPasteboardTypePNG, NSPasteboardTypeTIFF ]];
        if (!type)
            return {};
        const bool text = [type isEqualToString:NSPasteboardTypeString];
        NSData *raw = text ? [[board stringForType:type] dataUsingEncoding:NSUTF8StringEncoding]
                           : [board dataForType:type];
        if ([type isEqualToString:NSPasteboardTypeTIFF])
            raw = bitmap::encode(bitmap::decode(raw, @"public.tiff"));
        if (!raw.length || raw.length > limit(text ? 0 : 1) || revision != board.changeCount)
            return {};
        auto p = static_cast<const unsigned char *>(raw.bytes);
        return {text ? 0u : 1u, Bytes(p, p + raw.length)};
    }
}
inline bool localWrite(const Content &c) {
    @autoreleasepool {
        auto board = localBoard();
        if (c.kind == 0) {
            NSString *text = [[NSString alloc] initWithBytes:c.bytes.data()
                                                      length:c.bytes.size()
                                                    encoding:NSUTF8StringEncoding];
            if (!text)
                return false;
            [board clearContents];
            return [board setString:text forType:NSPasteboardTypeString];
        }
        // ImageIO accepts some trailing garbage; do not clear the old
        // pasteboard for a payload that violates the wire format.
        try {
            validate(c);
        } catch (const transfer::Interrupted &) {
            return false;
        }
        auto blob = [NSData dataWithBytes:c.bytes.data() length:c.bytes.size()];
        auto image = bitmap::decode(blob, @"public.png");
        if (!image)
            return false;
        auto item = [NSPasteboardItem new];
        if (![item setData:blob forType:NSPasteboardTypePNG])
            return false;
        NSData *tiff = image.TIFFRepresentation;
        if (tiff.length && tiff.length <= 72u * 1024 * 1024)
            [item setData:tiff forType:NSPasteboardTypeTIFF];
        [board clearContents];
        return [board writeObjects:@[ item ]];
    }
}
#else
struct Board {
    HWND owner = CreateWindowExW(0, L"STATIC", L"AnkiDesk", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
                                 GetModuleHandleW(nullptr), nullptr);
    bool opened = owner && OpenClipboard(owner);
    ~Board() {
        if (opened)
            CloseClipboard();
        if (owner)
            DestroyWindow(owner);
    }
};
inline Content localRead() {
    try {
        Bytes dib;
        {
            Board board;
            if (!board.opened || IsClipboardFormatAvailable(CF_HDROP))
                return {};
            const auto pngFormat = RegisterClipboardFormatW(L"PNG");
            const UINT formats[] = {CF_UNICODETEXT, pngFormat, CF_DIBV5, CF_DIB};
            for (auto format : formats) {
                if (!format || !IsClipboardFormatAvailable(format))
                    continue;
                auto memory = GetClipboardData(format);
                const auto n = memory ? GlobalSize(memory) : 0;
                if (!n || n > bitmap::rawLimit)
                    continue;
                const auto ptr = GlobalLock(memory);
                if (!ptr)
                    continue;
                struct Unlock {
                    HANDLE memory;
                    ~Unlock() { GlobalUnlock(memory); }
                } unlock{memory};
                const auto *start = static_cast<const unsigned char *>(ptr);
                if (format == CF_UNICODETEXT) {
                    if (n > 2 * (limit(0) + 16))
                        return {};
                    auto text = static_cast<const wchar_t *>(ptr);
                    auto end = std::find(text, text + n / 2, L'\0');
                    if (end == text + n / 2 || end == text)
                        return {};
                    int count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, int(end - text), nullptr, 0,
                                                    nullptr, nullptr);
                    if (count <= 0 || size_t(count) > limit(0))
                        return {};
                    Content out{0, Bytes(size_t(count))};
                    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, int(end - text),
                                            reinterpret_cast<char *>(out.bytes.data()), count, nullptr, nullptr) != count)
                        return {};
                    return out;
                }
                if (format == pngFormat) {
                    auto image = png::inspect({start, n});
                    return {1, Bytes(start, start + image.bytes)};
                }
                dib.assign(start, start + n);
                break;
            }
        }
        // No WIC work while the system clipboard is locked.
        if (!dib.empty())
            return {1, bitmap::encode(bitmap::readDib(dib))};
    } catch (const std::exception &) {
        return {};
    }
    return {};
}
struct BoardMemory {
    HGLOBAL handle = nullptr;
    BoardMemory() = default;
    BoardMemory(const BoardMemory &) = delete;
    ~BoardMemory() {
        if (handle)
            GlobalFree(handle);
    }
    bool assign(View bytes) {
        handle = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes.size());
        void *p = handle ? GlobalLock(handle) : nullptr;
        if (!p)
            return false;
        memcpy(p, bytes.data(), bytes.size());
        GlobalUnlock(handle);
        return true;
    }
    bool publish(UINT format) {
        if (!SetClipboardData(format, handle))
            return false;
        handle = nullptr; // system owns the data after a successful publication
        return true;
    }
};
inline bool localWrite(const Content &c) {
    try {
        BoardMemory primary, fallback;
        UINT format = CF_UNICODETEXT;
        if (!c.kind) {
            const auto *p = reinterpret_cast<const char *>(c.bytes.data());
            int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, p, int(c.bytes.size()), nullptr, 0);
            if (count <= 0)
                return false;
            std::wstring text(size_t(count) + 1, 0);
            if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, p, int(c.bytes.size()), text.data(), count) != count ||
                !primary.assign({reinterpret_cast<const unsigned char *>(text.data()), text.size() * sizeof(wchar_t)}))
                return false;
        } else {
            format = RegisterClipboardFormatW(L"PNG");
            if (!format || c.kind != 1 || !primary.assign(c.bytes) || !fallback.assign(bitmap::decodeToDib(c.bytes)))
                return false;
        }
        Board board;
        if (!board.opened || !EmptyClipboard() || !primary.publish(format))
            return false;
        if (c.kind)
            fallback.publish(CF_DIBV5); // original PNG already committed
        return true;
    } catch (const std::exception &) {
        return false;
    }
}
#endif

#ifdef AD_PATTERN_ONLY
inline uint64_t localRevision() { return 0; }
#elif defined(__APPLE__)
inline uint64_t localRevision() {
    @autoreleasepool {
        return static_cast<uint64_t>(localBoard().changeCount);
    }
}
#else
inline uint64_t localRevision() { return static_cast<uint64_t>(GetClipboardSequenceNumber()); }
#endif

class Clipboard {
    Exchange wire;
    bool started = false, closed = false, selected = true, paused = false;
    bool autoSync = true, peerMobile = false, previousAuto = true;
    uint64_t lastRevision = 0;
    std::optional<transfer::Digest> lastWrittenDigest;
    Clock::time_point suppressUntil{}, nextPoll{};
    State previous;
    std::string error;
    void report() {
        State state = paused ? State{} : wire.state();
        if (!error.empty())
            state.result = error;
        if (state == previous && autoSync == previousAuto)
            return;
        previous = state;
        previousAuto = autoSync;
        emit({{"op", "clipboard"},
              {"ready", state.ready},
              {"busy", state.busy},
              {"id", state.offerId},
              {"kind", state.kind},
              {"size", state.size},
              {"result", state.result},
              {"autoSync", autoSync}});
    }

  public:
    Pending pending;
    bool automatic() const { return !closed && autoSync; }
    void configure(bool autoEnabled, bool mobile, bool relayed = false) {
        autoSync = autoEnabled;
        peerMobile = mobile;
        wire.allowImages(!relayed);
    }
    // Keep the optional channel but revoke unfinished approvals. The ordered
    // exchange retains its monotonic offer IDs, so an old decision cannot
    // accidentally accept the first new item after reconnect.
    void suspend(bool value) {
        if (closed || paused == value)
            return;
        paused = value;
        error.clear();
        if (value) {
            try {
                wire.cancel();
            } catch (...) {
                wire.close();
                closed = true;
                pending.fail();
                error = "unavailable";
            }
        } else {
            lastRevision = localRevision();
        }
        report();
    }
    void tick(bool open, auto send) {
        if (closed)
            return;
        try {
            if (!started) {
                if (!open)
                    return;
                lastRevision = localRevision();
                wire.start(send, [this](const Content &c) {
                    const bool ok = localWrite(c);
                    if (ok) {
                        lastRevision = localRevision();
                        lastWrittenDigest = transfer::digest(c.bytes);
                        suppressUntil = Clock::now() + 1500ms;
                    }
                    return ok;
                });
                started = true;
            }
            if (!open)
                throw transfer::Interrupted("clipboard closed");
            const auto now = Clock::now();
            for (int n = 0; n < 8; ++n) {
                auto packet = pending.pop();
                if (packet.empty())
                    break;
                wire.read(packet, now);
                if (paused)
                    wire.cancel();
                else if (auto id = wire.state().offerId) {
                    if (autoSync)
                        wire.decide(id, true, now);
                    else if (!selected)
                        wire.cancel();
                }
                error.clear();
            }
            wire.tick(now);
            if (autoSync && !paused && wire.state().ready && !wire.state().busy && !wire.state().offerId &&
                now >= nextPoll) {
                nextPoll = now + 250ms;
                const auto rev = localRevision();
                if (rev != lastRevision) {
                    lastRevision = rev;
                    auto item = localRead();
                    if (!item.bytes.empty()) {
                        const auto d = transfer::digest(item.bytes);
                        const bool echoed = lastWrittenDigest && *lastWrittenDigest == d && now < suppressUntil;
                        const bool mobileBlocked =
                            item.kind == 1 && peerMobile && !png::fitsAndroid(png::inspect(item.bytes));
                        if (!echoed && !mobileBlocked)
                            wire.offerContent(std::move(item), now);
                    }
                }
            }
        } catch (...) {
            wire.close();
            closed = true;
            pending.fail();
            error = "unavailable";
        }
        report();
    }
    void action(const Json &cmd) {
        if (closed)
            return;
        auto op = cmd.at("op").get<std::string>();
        error.clear();
        try {
            if (op == "clipboard-auto") {
                const bool next = cmd.at("enabled").get<bool>();
                if (next && !autoSync)
                    lastRevision = localRevision();
                else if (!next && wire.state().offerId)
                    wire.cancel();
                autoSync = next;
            } else if (op == "clipboard-focus") {
                selected = cmd.at("selected").get<bool>();
                if (paused || (!autoSync && !selected))
                    wire.cancel();
            } else if (paused || (!autoSync && !selected) || !wire.state().ready) {
                return;
            } else if (op == "clipboard-send") {
                if (wire.state().busy || wire.state().offerId)
                    return;
                auto item = localRead();
                if (item.bytes.empty())
                    error = "empty";
                else if (item.kind == 1 && cmd.at("mobile").get<bool>() && !png::fitsAndroid(png::inspect(item.bytes)))
                    error = "mobile-size";
                else
                    wire.offerContent(std::move(item), Clock::now());
            } else if (op == "clipboard-accept" || op == "clipboard-decline") {
                wire.decide(cmd.at("id").get<uint32_t>(), op == "clipboard-accept", Clock::now());
            }
        } catch (...) {
            error = "failed";
        }
        report();
    }
};
} // namespace ad::exchange
