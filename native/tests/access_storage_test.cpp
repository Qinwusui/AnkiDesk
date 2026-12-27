// Exercise the real profile writer in a disposable directory, never the login Keychain.
#if !defined(AD_TEST_ORIGIN) || !defined(__APPLE__) || defined(NDEBUG)
#error macOS fixture only
#endif
#include "../agent/identity.hpp"
#include <cassert>
#include <cstdlib>

namespace ad {
KeyResult macKey(const std::string &, bool, std::array<unsigned char, 32> &, bool) { std::abort(); }
} // namespace ad

int main() {
    assert(sodium_init() >= 0);
    ad::Vault vault("https://example.invalid", "fixture@example.invalid", "test-fd");
    ad::Identity host;
    host.user = "10101010-0000-4000-8000-000000000001";
    host.device = "20101010-0000-4000-8000-000000000002";
    host.refresh = "fixture";
    vault.save(host, true);
    auto verify = [&](std::string_view expected, bool required) {
        ad::Identity restored;
        assert(vault.load(restored));
        for (const auto *id : {&host, &restored}) {
            assert(id->access.force == required);
            const auto value = id->access.permanent.get();
            assert(std::string_view(reinterpret_cast<const char *>(value.data()), value.size()) == expected);
        }
    };
    vault.saveAccess(host, "fixture", true);
    vault.saveAccess(host, "", false, true);
    verify("fixture", false);
    vault.saveAccess(host, "", true, true);
    verify("fixture", true);
    vault.saveAccess(host, "replacement", false);
    verify("replacement", false);
    vault.saveAccess(host, "", false, false);
    verify("", false);
}
