#pragma once
#include "../transfer/send.hpp"
#include <cstdio>
#include <filesystem>
#include <fstream>
#ifdef _WIN32
#include <io.h>
#include <fcntl.h>
#endif
namespace t = ad::transfer;
namespace fs = std::filesystem;
struct Pipe : t::Wire {
    void send(t::View v) override {
        t::require(!v.empty() && v.size() <= 16400);
        unsigned char length[] = {0, 0, uint8_t(v.size() >> 8), uint8_t(v.size())};
        t::require(fwrite(length, 1, 4, stdout) == 4 && fwrite(v.data(), 1, v.size(), stdout) == v.size() &&
                   !fflush(stdout));
    }
    t::Bytes receive() override {
        unsigned char b[4];
        t::require(fread(b, 1, 4, stdin) == 4 && !b[0] && !b[1]);
        size_t n = b[2] * 256 + b[3];
        t::require(n && n <= 16400);
        t::Bytes v(n);
        t::require(fread(v.data(), 1, n, stdin) == n);
        return v;
    }
};
struct Files : t::Source {
    std::ifstream file;
    fs::path path;
    fs::file_time_type modified;
    void open(size_t i, const t::Entry &entry) override {
        t::require(i == 1 || i == 2);
        path = i == 1 ? "payload" : "empty";
        t::require(!fs::is_symlink(path) && fs::is_regular_file(path) && fs::file_size(path) == entry.size);
        modified = fs::last_write_time(path);
        file.open(path, std::ios::binary);
        t::require(file.good());
    }
    void read(std::span<unsigned char> b) override {
        t::require(bool(file.read((char *)b.data(), b.size())));
    }
    void verify() override {
        t::require(file.peek() == EOF && file.eof() && !file.bad() && fs::last_write_time(path) == modified);
        file.close();
    }
};
