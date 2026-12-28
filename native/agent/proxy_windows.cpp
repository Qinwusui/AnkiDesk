#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wincrypt.h>
#include <winhttp.h>
#include "proxy.hpp"
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <sodium.h>
#include <vector>

namespace ad::proxy {
namespace fs = std::filesystem;

namespace {

constexpr char kEntropy[] = "ankidesk.proxy.v1";

fs::path credPath(const fs::path &dir) { return dir / "proxy.cred"; }

std::wstring utf8ToWide(std::string_view s) {
    if (s.empty())
        return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    if (len <= 0)
        return {};
    std::wstring out(size_t(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), out.data(), len);
    return out;
}

std::string wideToUtf8(const wchar_t *w) {
    if (!w || !*w)
        return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (len <= 1)
        return {};
    std::string out(size_t(len - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, out.data(), len - 1, nullptr, nullptr);
    return out;
}

std::string toLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s)
        out.push_back(char(std::tolower(c)));
    return out;
}

std::string extractTargetHost(std::string_view url) {
    size_t pos = url.find("://");
    if (pos != std::string_view::npos)
        url.remove_prefix(pos + 3);
    if (size_t cut = url.find_first_of("/?#"); cut != std::string_view::npos)
        url = url.substr(0, cut);
    if (!url.empty() && url.front() == '[') {
        size_t end = url.find(']');
        if (end != std::string_view::npos)
            return toLowerAscii(url.substr(1, end - 1));
    }
    if (size_t colon = url.rfind(':'); colon != std::string_view::npos)
        url = url.substr(0, colon);
    return toLowerAscii(url);
}

bool hostMatchesBypass(const std::string &host, const std::string &bypassList) {
    if (host.empty() || bypassList.empty())
        return false;
    size_t start = 0;
    while (start < bypassList.size()) {
        size_t end = bypassList.find(';', start);
        if (end == std::string::npos)
            end = bypassList.size();
        std::string_view rule(bypassList.data() + start, end - start);
        while (!rule.empty() && (rule.front() == ' ' || rule.front() == '\t'))
            rule.remove_prefix(1);
        while (!rule.empty() && (rule.back() == ' ' || rule.back() == '\t'))
            rule.remove_suffix(1);
        std::string low = toLowerAscii(rule);
        if (low == "<local>" && host.find('.') == std::string::npos)
            return true;
        if (!low.empty()) {
            if (low.front() == '*') {
                std::string_view suffix(low.data() + 1, low.size() - 1);
                if (host.size() >= suffix.size() &&
                    host.compare(host.size() - suffix.size(), suffix.size(), suffix) == 0)
                    return true;
            } else if (host == low) {
                return true;
            }
        }
        start = end + 1;
    }
    return false;
}

WireProxy parseWinProxyList(const std::string &proxyList) {
    if (proxyList.empty())
        return {};
    std::optional<Config> httpsPick, httpPick, socksPick, barePick;
    size_t start = 0;
    while (start < proxyList.size()) {
        size_t end = proxyList.find(';', start);
        if (end == std::string::npos)
            end = proxyList.size();
        std::string_view entry(proxyList.data() + start, end - start);
        while (!entry.empty() && (entry.front() == ' ' || entry.front() == '\t'))
            entry.remove_prefix(1);
        while (!entry.empty() && (entry.back() == ' ' || entry.back() == '\t'))
            entry.remove_suffix(1);
        if (size_t eq = entry.find('='); eq != std::string_view::npos) {
            std::string scheme = toLowerAscii(entry.substr(0, eq));
            std::string_view addr = entry.substr(eq + 1);
            if (scheme == "https")
                httpsPick = parseUri(addr, Mode::Http);
            else if (scheme == "http")
                httpPick = parseUri(addr, Mode::Http);
            else if (scheme == "socks" || scheme == "socks5")
                socksPick = parseUri(addr, Mode::Socks5);
        } else if (!entry.empty()) {
            barePick = parseUri(entry, Mode::Http);
        }
        start = end + 1;
    }
    auto pick = httpsPick ? httpsPick : (httpPick ? httpPick : (socksPick ? socksPick : barePick));
    if (!pick)
        return {};
    return WireProxy{pick->mode, std::move(pick->host), pick->port, std::move(pick->username),
                     std::move(pick->password)};
}

} // namespace

std::optional<std::string> loadStoredPassword(const fs::path &dir) {
    if (dir.empty())
        return std::nullopt;
    std::error_code ec;
    auto path = credPath(dir);
    if (!fs::is_regular_file(path, ec) || fs::is_symlink(path, ec))
        return std::nullopt;
    auto sz = fs::file_size(path, ec);
    if (ec || sz == 0 || sz > 8192)
        return std::nullopt;
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return std::nullopt;
    std::vector<BYTE> cipher(static_cast<size_t>(sz));
    if (!in.read(reinterpret_cast<char *>(cipher.data()), std::streamsize(cipher.size())))
        return std::nullopt;
    DATA_BLOB inBlob{DWORD(cipher.size()), cipher.data()};
    DATA_BLOB ent{DWORD(sizeof(kEntropy) - 1), reinterpret_cast<BYTE *>(const_cast<char *>(kEntropy))};
    DATA_BLOB outBlob{};
    if (!CryptUnprotectData(&inBlob, nullptr, &ent, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &outBlob))
        return std::nullopt;
    std::optional<std::string> result;
    if (outBlob.cbData > 0 && outBlob.cbData <= 256)
        result.emplace(reinterpret_cast<const char *>(outBlob.pbData), size_t(outBlob.cbData));
    sodium_memzero(outBlob.pbData, outBlob.cbData);
    LocalFree(outBlob.pbData);
    return result;
}

bool storePassword(const fs::path &dir, const std::string &password) {
    if (dir.empty() || password.empty() || !validCredChars(password))
        return false;
    DATA_BLOB inBlob{DWORD(password.size()), reinterpret_cast<BYTE *>(const_cast<char *>(password.data()))};
    DATA_BLOB ent{DWORD(sizeof(kEntropy) - 1), reinterpret_cast<BYTE *>(const_cast<char *>(kEntropy))};
    DATA_BLOB outBlob{};
    if (!CryptProtectData(&inBlob, L"AnkiDesk Proxy", &ent, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &outBlob))
        return false;
    auto path = credPath(dir);
    auto tmp = path;
    tmp += L".tmp";
    bool ok = false;
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (out) {
            out.write(reinterpret_cast<const char *>(outBlob.pbData), std::streamsize(outBlob.cbData));
            out.flush();
            ok = bool(out);
        }
    }
    LocalFree(outBlob.pbData);
    if (!ok) {
        std::error_code ec;
        fs::remove(tmp, ec);
        return false;
    }
    std::error_code ec;
    fs::rename(tmp, path, ec);
    if (ec) {
        fs::remove(path, ec);
        ec.clear();
        fs::rename(tmp, path, ec);
    }
    return !ec;
}

void clearStoredPassword(const fs::path &dir) {
    if (dir.empty())
        return;
    std::error_code ec;
    fs::remove(credPath(dir), ec);
}

WireProxy resolveSystemProxy(std::string_view targetUrl) {
    WINHTTP_CURRENT_USER_IE_PROXY_CONFIG ie{};
    if (!WinHttpGetIEProxyConfigForCurrentUser(&ie))
        return {};
    WireProxy out;
    std::string targetHost = extractTargetHost(targetUrl);
    if (ie.fAutoDetect || ie.lpszAutoConfigUrl) {
        HINTERNET session = WinHttpOpen(L"AnkiDesk/1.0", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME,
                                        WINHTTP_NO_PROXY_BYPASS, 0);
        if (session) {
            WinHttpSetTimeouts(session, 2000, 2000, 2000, 2000);
            WINHTTP_AUTOPROXY_OPTIONS opts{};
            if (ie.fAutoDetect) {
                opts.dwFlags |= WINHTTP_AUTOPROXY_AUTO_DETECT;
                opts.dwAutoDetectFlags = WINHTTP_AUTO_DETECT_TYPE_DHCP | WINHTTP_AUTO_DETECT_TYPE_DNS_A;
            }
            if (ie.lpszAutoConfigUrl) {
                opts.dwFlags |= WINHTTP_AUTOPROXY_CONFIG_URL;
                opts.lpszAutoConfigUrl = ie.lpszAutoConfigUrl;
            }
            opts.fAutoLogonIfChallenged = FALSE;
            WINHTTP_PROXY_INFO info{};
            std::wstring wurl = utf8ToWide(targetUrl);
            if (!wurl.empty() && WinHttpGetProxyForUrl(session, wurl.c_str(), &opts, &info)) {
                if (info.dwAccessType == WINHTTP_ACCESS_TYPE_NAMED_PROXY && info.lpszProxy) {
                    std::string bypass = wideToUtf8(info.lpszProxyBypass);
                    if (!hostMatchesBypass(targetHost, bypass))
                        out = parseWinProxyList(wideToUtf8(info.lpszProxy));
                }
                if (info.lpszProxy)
                    GlobalFree(info.lpszProxy);
                if (info.lpszProxyBypass)
                    GlobalFree(info.lpszProxyBypass);
            }
            WinHttpCloseHandle(session);
        }
    } else if (ie.lpszProxy) {
        std::string bypass = wideToUtf8(ie.lpszProxyBypass);
        if (!hostMatchesBypass(targetHost, bypass))
            out = parseWinProxyList(wideToUtf8(ie.lpszProxy));
    }
    if (ie.lpszAutoConfigUrl)
        GlobalFree(ie.lpszAutoConfigUrl);
    if (ie.lpszProxy)
        GlobalFree(ie.lpszProxy);
    if (ie.lpszProxyBypass)
        GlobalFree(ie.lpszProxyBypass);
    return out;
}

} // namespace ad::proxy
