#pragma once
#include "account.hpp"
#include "transport.hpp"
#include <nlohmann/json.hpp>
namespace ad {
struct SignInRejection : Denied {
    SignInIssue issue;
    unsigned seconds;
    explicit SignInRejection(SignInIssue reason, unsigned retry = 0)
        : Denied("account operation rejected"), issue(reason), seconds(retry) {}
};
// This branch never handles renewal, revocation, logout, device or signal
// requests. In particular, a sign-in hint cannot invalidate a saved identity.
inline void checkAccountStatus(std::string_view path, long status, const std::string &body, int64_t retry) {
    const bool login = path == "/v1/auth/login", registration = path == "/v1/auth/register",
               verification = path == "/v1/auth/verify-email";
    if (!(login || registration || verification) || status < 400 || status >= 500)
        return;
    if (status == 429)
        throw SignInRejection(SignInIssue::limited, retry > 0 && retry <= 86400 ? unsigned(retry) : 0);
    if (body.size() > 4096)
        throw SignInRejection(SignInIssue::denied);
    auto packet = nlohmann::json::parse(body, nullptr, false);
    if (!packet.is_object() || !packet.contains("error"))
        throw SignInRejection(SignInIssue::denied);
    const auto &err = packet.at("error");
    if (!err.is_object() || !err.contains("code"))
        throw SignInRejection(SignInIssue::denied);
    const auto &code = err.at("code");
    if (login && status == 403 && code == "email_not_verified")
        throw SignInRejection(SignInIssue::verification);
    if (registration && status == 409 && code == "email_already_registered")
        throw SignInRejection(SignInIssue::emailRegistered);
    if (registration && status == 400 && code == "captcha_required")
        throw SignInRejection(SignInIssue::captchaRequired);
    if (login && status == 401 && code == "invalid_credentials")
        throw SignInRejection(SignInIssue::credentials);
    if (verification && status == 400 && code == "invalid_code")
        throw SignInRejection(SignInIssue::code);
    if (status == 400 && code == "invalid_input" && err.contains("field")) {
        if (err.at("field") == "email")
            throw SignInRejection(SignInIssue::email);
        if (registration && err.at("field") == "password")
            throw SignInRejection(SignInIssue::password);
    }
    throw SignInRejection(SignInIssue::denied);
}
} // namespace ad
