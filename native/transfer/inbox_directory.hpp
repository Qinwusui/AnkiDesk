#pragma once
#include "send.hpp"
#include <string_view>

namespace ad::transfer {
// This guard is additional to native handle validation and an empty-directory
// requirement on first use. Never apply it to ordinary manual transfers.
inline bool inboxLocation(std::string path) {
    std::replace(path.begin(), path.end(), '\\', '/');
    for (auto &c : path)
        if (c >= 'A' && c <= 'Z')
            c = char(c - 'A' + 'a');
    std::string_view rest(path);
    if (rest.size() > 2 && rest[1] == ':')
        rest.remove_prefix(2);
    if (!rest.starts_with('/'))
        return false;
    rest.remove_prefix(1);
    size_t depth = 0;
    for (;;) {
        auto split = rest.find('/');
        auto name = rest.substr(0, split);
        if (name.empty() || name == "." || name == ".." || name.ends_with('.') || name.ends_with(' '))
            return false;
        if (!depth && (name == "windows" || name == "program files" || name == "program files (x86)" ||
                       name == "programdata" || name == "system" || name == "applications" || name == "etc" ||
                       name == "bin" || name == "sbin" || name == "usr" || name == "opt"))
            return false;
        if (name == "library" || name == "launchagents" || name == "launchdaemons" || name == "appdata" ||
            name == "startup" || name == "start menu" || name == ".ssh" || name == ".config" ||
            name == ".local" || name == ".gnupg" || name == ".git" || name.ends_with(".app"))
            return false;
        ++depth;
        if (split == rest.npos)
            return depth >= 2 && !name.starts_with('.') && !name.starts_with('$');
        rest.remove_prefix(split + 1);
    }
}
} // namespace ad::transfer
