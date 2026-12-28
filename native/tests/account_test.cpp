#include "../agent/account_error.hpp"
#include <cassert>
#include <iostream>
using namespace ad;
using Issue = SignInIssue;
using Kind = SignIn::Kind;
int main() {
    auto valid = [](Kind k, std::string_view text) {
        return SignIn(k, "demo@example.invalid", text).validate();
    };
    assert(valid(Kind::registration, "短短短短短短短") == Issue::password);
    assert(valid(Kind::registration, "示例密码八个字符") == Issue::none);
    assert(valid(Kind::registration, "🟠🟠🟠🟠") == Issue::password);
    assert(valid(Kind::registration, std::string(256, 'x')) == Issue::none);
    assert(valid(Kind::registration, std::string(257, 'x')) == Issue::password);
    assert(valid(Kind::login, "short") == Issue::none);
    assert(valid(Kind::verification, "000014") == Issue::none &&
           valid(Kind::verification, "１２３４５６") == Issue::code);
    assert(valid(Kind::verification, "12a456") == Issue::code);
    assert(SignIn(Kind::login, "demo@@example.invalid", "xx").validate() == Issue::email);
    const std::string login = "/v1/auth/login", verify = "/v1/auth/verify-email", reg = "/v1/auth/register";
    auto expect = [](const std::string &path, long status, const std::string &data, Issue issue,
                     int seconds = 0, int remaining = 0) {
        try {
            checkAccountStatus(path, status, data, seconds);
            assert(issue == Issue::none);
        } catch (const SignInRejection &e) {
            assert(e.issue == issue && e.seconds == unsigned(remaining));
            assert(std::string(e.what()) == "account operation rejected");
        }
    };
    const auto pending = R"({"error":{"code":"email_not_verified","message":"untrusted detail"}})";
    expect(login, 403, pending, Issue::verification);
    expect(verify, 403, pending, Issue::denied);
    expect(login, 401, pending, Issue::denied);
    expect(reg, 409, R"({"error":{"code":"email_already_registered"}})", Issue::emailRegistered);
    expect(login, 409, R"({"error":{"code":"email_already_registered"}})", Issue::denied);
    expect(reg, 400, R"({"error":{"code":"email_already_registered"}})", Issue::denied);
    expect(reg, 400, R"({"error":{"code":"captcha_required"}})", Issue::captchaRequired);
    expect(login, 400, R"({"error":{"code":"captcha_required"}})", Issue::denied);
    expect(login, 401, R"({"error":{"code":"invalid_credentials"}})", Issue::credentials);
    expect(reg, 400, R"({"error":{"code":"invalid_input","field":"password"}})", Issue::password);
    expect(login, 400, R"({"error":{"code":"invalid_input","field":"email"}})", Issue::email);
    expect(verify, 400, R"({"error":{"code":"invalid_code"}})", Issue::code);
    expect(verify, 429, "", Issue::limited, 89, 89);
    expect(login, 429, "", Issue::limited, -1);
    expect(reg, 429, "", Issue::limited, 100000);
    for (auto path : {"/v1/devices", "/v1/auth/refresh", "/v1/auth/logout"})
        expect(path, 403, pending, Issue::none);
    expect(login, 200, pending, Issue::none);
    expect(login, 503, pending, Issue::none);
    expect(login, 403, std::string(5000, ' ') + pending, Issue::denied);
    for (auto text : {"not-json", "null", "{}", "[]", R"({"error":{"code":{}}})"})
        expect(login, 403, text, Issue::denied);
    std::cout << "PASS sign-in validation, Unicode, bounded retry, error mapping, renewal isolation\n";
}
