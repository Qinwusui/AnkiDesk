#pragma once
#include <filesystem>
#include <string>
namespace ad {
std::filesystem::path executableDirectory();
std::filesystem::path profileDirectory();
std::string defaultDownloadDirectory();
bool ensureDirectory(const std::string &utf8Path);
} // namespace ad
