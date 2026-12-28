#pragma once
#include <sodium.h>
#include <string>
#include <string_view>
#include <algorithm>
namespace ad {
// Only allowlisted, local identifiers can cross into Qt. Never forward an
// HTTP body, server-supplied detail or bearer token as user-facing feedback.
enum class SignInIssue {
    none,
    email,
    password,
    credentials,
    verification,
    emailRegistered,
    captchaRequired,
    captchaFailed,
    code,
    limited,
    unavailable,
    sourceBusy,
    sourceInvalid,
    sourceChanged,
    sourceCancelled,
    denied
};
inline const char *issueName(SignInIssue issue) {
    switch (issue) {
    case SignInIssue::none:
        return "";
    case SignInIssue::email:
        return "email";
    case SignInIssue::password:
        return "password";
    case SignInIssue::credentials:
        return "credentials";
    case SignInIssue::verification:
        return "verification";
    case SignInIssue::emailRegistered:
        return "email-registered";
    case SignInIssue::captchaRequired:
        return "captcha-required";
    case SignInIssue::captchaFailed:
        return "captcha-failed";
    case SignInIssue::code:
        return "code";
    case SignInIssue::limited:
        return "limited";
    case SignInIssue::sourceBusy:
        return "source-busy";
    case SignInIssue::sourceInvalid:
        return "source-invalid";
    case SignInIssue::sourceChanged:
        return "source-changed";
    case SignInIssue::sourceCancelled:
        return "source-cancelled";
    case SignInIssue::unavailable:
        return "unavailable";
    default:
        return "denied";
    }
}
// The UI may submit a single interactive credential on the inherited channel.
// Its origin, profile location and device key are never supplied by the child.
struct SignIn {
    enum class Kind { login, registration, verification, upgrade } kind;
    std::string email, secret, captchaToken;
    SignIn(Kind k, std::string_view address, std::string_view value, std::string_view captcha = {})
        : kind(k), email(address), secret(value), captchaToken(captcha) {}
    SignIn(const SignIn &) = delete;
    ~SignIn() {
        sodium_memzero(secret.data(), secret.size());
        sodium_memzero(captchaToken.data(), captchaToken.size());
    }
    SignInIssue validate() const {
        auto at = email.find('@');
        if (email.size() > 254 || at == std::string::npos || at == 0 || at + 1 == email.size() ||
            email.find('@', at + 1) != std::string::npos ||
            std::any_of(email.begin(), email.end(), [](unsigned char c) { return c <= 32 || c == 127; }))
            return SignInIssue::email;
#ifdef AD_TEST_ORIGIN
        if (!email.ends_with("@example.invalid"))
            return SignInIssue::email;
#endif
        if (kind == Kind::verification)
            return secret.size() == 6 && secret.find_first_not_of("0123456789") == std::string::npos
                       ? SignInIssue::none
                       : SignInIssue::code;
        // JSON parsing has already validated UTF-8. Count leading bytes, not
        // UTF-16 units; the registration endpoint limits runes AND bytes.
        if (kind == Kind::registration &&
            (secret.size() > 256 || std::count_if(secret.begin(), secret.end(),
                                                  [](unsigned char c) { return (c & 0xc0) != 0x80; }) < 8))
            return SignInIssue::password;
        return !secret.empty() && secret.size() <= 512 && secret.find('\0') == std::string::npos
                   ? SignInIssue::none
                   : SignInIssue::denied;
    }
};
} // namespace ad
