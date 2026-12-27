#include "file_io.hpp"
#include "file_sink.hpp"
int main(int argc, char **argv) {
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    if (sodium_init() < 0 || !fs::current_path().filename().string().starts_with("transfer-lab-"))
        return 64;
    try {
        if (argc == 2 && std::string_view(argv[1]) == "receive") {
            Pipe pipe;
            auto offer = t::readOffer(pipe);
            std::string approved;
            std::ifstream("approved") >> approved;
            t::require(offer.hash == approved && offer.count == 3 && offer.summary == u"Lab");
            FixtureSink dest;
            t::Receiver(pipe).receiveApproved(offer, dest);
            return 0;
        }
        t::Manifest m;
        m.add({-1, u"Lab", true, 0, 1});
        m.add({0, u"数据-🌙.bin", false, fs::file_size("payload"), 2});
        m.add({0, u"empty", false, 0, 3});
        if (argc == 2 && std::string_view(argv[1]) == "manifest") {
            puts(t::hex(m.hash.value()).c_str());
            return 0;
        }
        Pipe pipe;
        Files files;
        t::Sender tx(pipe);
        if (argc == 2 && std::string_view(argv[1]) == "limit")
            tx.limit = []() { return 4 * 1024 * 1024; };
        uint64_t last = 0;
        tx.progress = [&](uint64_t n) {
            t::require(n >= last && n <= m.total);
            last = n;
        };
        tx.run(u"f3eaca94-3776-4f6b-aa09-98fd5d78ad38", m, files);
        t::require(last == m.total);
    } catch (const std::exception &e) {
        fprintf(stderr, "%s\n", e.what());
        return 3;
    }
}
