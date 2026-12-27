#pragma once
#include "send.hpp"
#include <set>
namespace ad::transfer {
struct Approval {
    std::u16string id, summary;
    uint32_t count;
    uint64_t bytes;
    std::string hash;
    bool paste = false;
};
inline Approval readOffer(Wire &wire) {
    Reader in(wire.receive(), offer);
    Approval a{};
    a.id = text(in, 36);
    a.summary = text(in, 240);
    require(a.id.size() == 36 && !a.summary.empty());
    for (size_t i = 0; i < a.id.size(); ++i) {
        auto c = a.id[i];
        if (i == 8 || i == 13 || i == 18 || i == 23)
            require(c == u'-');
        else
            require((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'));
    }
    a.count = uint32_t(in.integer(4));
    a.bytes = in.integer(8);
    require(a.count && a.count <= 100000 && a.bytes <= INT64_MAX);
    auto key = text(in, 64);
    require(key.size() == 64 && key.find_first_not_of(u"0123456789abcdef") == std::u16string::npos);
    a.hash.assign(key.begin(), key.end());
    auto mode = in.integer(1);
    require(mode <= 1);
    a.paste = mode == 1;
    in.end();
    return a;
}
struct Checkpoint {
    size_t index = 0;
    uint64_t offset = 0;
    Sha256 prefix;
};
// Only a user-approved local destination can instantiate a sink. Withhold the
// final receipt until files are published without overwriting existing paths.
struct Sink {
    virtual Checkpoint prepare(const Manifest &m) = 0;
    virtual void directory(size_t index, const Entry &entry) = 0;
    virtual void open(size_t index, const Entry &entry, uint64_t offset) = 0;
    virtual void write(View bytes) = 0;
    virtual void publish(const Digest &expected) = 0;
    virtual ~Sink() = default;
};
class Receiver : public FilePacer {
    Wire &wire;
    uint64_t consumed = 0;
    void acknowledge() {
        if (++consumed % ackEvery == 0) {
            Packet p(ack);
            p.integer(consumed, 8);
            wire.send(p.value);
        }
    }
    Manifest readManifest(const Approval &a) {
        Reader(wire.receive(), begin).end();
        Manifest m;
        std::vector<unsigned> depths;
        std::set<std::pair<int, std::u16string>> names;
        for (size_t i = 0; i < a.count; ++i) {
            Reader r(wire.receive(), meta);
            auto raw = r.integer(4);
            require(raw == UINT32_MAX || raw < i);
            int parent = raw == UINT32_MAX ? -1 : int(raw);
            unsigned depth = parent < 0 ? 1 : depths[parent] + 1;
            require(depth <= 64);
            depths.push_back(depth);
            auto name = text(r, 240);
            if (!i)
                require(name == a.summary);
            require(names.emplace(parent, name).second);
            auto folder = r.integer(1);
            require(folder <= 1);
            Entry entry{parent, std::move(name), folder != 0, r.integer(8), r.integer(8)};
            r.end();
            m.add(std::move(entry));
            require(m.total <= a.bytes);
            acknowledge();
        }
        require(m.total == a.bytes && hex(m.hash.value()) == a.hash);
        return m;
    }

  public:
    explicit Receiver(Wire &stream) : wire(stream) {}
    std::function<void(uint64_t)> progress = [](uint64_t) {};
    std::function<void(uint64_t, uint64_t)> verifying = [](uint64_t, uint64_t) {};
    std::function<void(uint64_t)> cursorReady = [](uint64_t) {};
    void receiveApproved(const Approval &a, Sink &dest, std::u16string_view label = {}) {
        require(a.count && a.count <= 100000 && !consumed);
        Packet allowed(accept);
        require(a.paste ? validLabel(label) : label.empty());
        allowed.text(label);
        wire.send(allowed.value);
        auto m = readManifest(a);
        auto checkpoint = dest.prepare(m);
        require(checkpoint.index <= m.entries.size());
        require(checkpoint.offset <=
                (checkpoint.index < m.entries.size() ? m.entries[checkpoint.index].size : 0));
        cursorReady(checkpoint.offset);
        Packet p(resume);
        p.integer(checkpoint.index, 4);
        p.integer(checkpoint.offset, 8);
        p.append(checkpoint.prefix.value());
        wire.send(p.value);
        uint64_t completed = 0;
        for (size_t i = 0; i < m.entries.size(); ++i) {
            if (cancelled())
                throw Interrupted("cancelled");
            const auto &e = m.entries[i];
            if (i < checkpoint.index) {
                completed += e.size;
                continue;
            }
            if (e.directory) {
                dest.directory(i, e);
                continue;
            }
            uint64_t pos = i == checkpoint.index ? checkpoint.offset : 0;
            Sha256 file = pos ? checkpoint.prefix : Sha256{};
            dest.open(i, e, pos);
            progress(completed + pos);
            while (pos < e.size) {
                if (cancelled())
                    throw Interrupted("cancelled");
                Reader r(wire.receive(), data);
                require(r.integer(4) == i && r.integer(8) == pos);
                auto remaining = View(r.buffer).subspan(r.pos);
                require(remaining.size() > 32 && remaining.size() <= 32 + payload);
                auto chunk = remaining.subspan(32);
                require(chunk.size() <= e.size - pos &&
                        sodium_memcmp(remaining.data(), digest(chunk).data(), 32) == 0);
                pace(chunk.size());
                dest.write(chunk);
                file.add(chunk);
                pos += chunk.size();
                progress(completed + pos);
                acknowledge();
            }
            Reader final(wire.receive(), endFile);
            require(final.integer(4) == i);
            auto expected = final.hash();
            final.end();
            require(expected == file.value());
            verifying(completed + pos, e.size);
            dest.publish(expected);
            completed += pos;
            acknowledge();
        }
        require(completed == m.total);
        Reader(wire.receive(), finish).end();
        wire.send(Packet(received).value);
        Reader(wire.receive(), close).end();
    }
};
} // namespace ad::transfer
