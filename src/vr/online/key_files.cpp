// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/online/key_files.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <optional>
#include <vector>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace PSXR::VR::Online {

namespace {

namespace fs = std::filesystem;

std::mutex g_mutex;
std::string g_dir;
std::optional<std::string> g_key;
std::vector<std::function<void()>> g_changed;

} // namespace

std::string_view Trimmed(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) {
        return {};
    }
    return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

void SetDataDir(const std::string& dir) {
    std::scoped_lock lock{g_mutex};
    g_dir = dir;
    if (!g_dir.empty() && g_dir.back() != '/') {
        g_dir += '/';
    }
    g_key.reset();
}

std::string DataDir() {
    std::scoped_lock lock{g_mutex};
    return g_dir;
}

std::string ReadKeyFile(const char* name) {
    const std::string path = DataDir() + name;
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return {};
    }
#ifndef _WIN32
    struct stat st {};
    if (::stat(path.c_str(), &st) == 0 && (st.st_mode & 077) != 0) {
        ::chmod(path.c_str(), S_IRUSR | S_IWUSR);
    }
#endif
    std::string text(4096, '\0');
    in.read(text.data(), static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<std::size_t>(in.gcount()));
    return text;
}

bool WriteKeyFile(const char* name, std::string_view text) {
    const std::string dir = DataDir();
    const std::string path = dir + name;
    std::error_code ec;
    if (text.empty()) {
        fs::remove(path, ec);
        return !ec;
    }
    fs::create_directories(dir, ec);
    const std::string part = path + ".new";
    fs::remove(part, ec);
#ifndef _WIN32
    // The rights first, then what is secret.
    const int file = ::open(part.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, S_IRUSR | S_IWUSR);
    if (file < 0) {
        return false;
    }
    bool written = true;
    for (std::size_t at = 0; written && at < text.size();) {
        const ssize_t n = ::write(file, text.data() + at, text.size() - at);
        written = n > 0;
        at += n > 0 ? static_cast<std::size_t>(n) : 0;
    }
    written = ::close(file) == 0 && written;
#else
    std::ofstream out(part, std::ios::binary | std::ios::trunc);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.close();
    const bool written = out.good();
#endif
    if (written) {
        fs::rename(part, path, ec);
    }
    if (!written || ec) {
        fs::remove(part, ec);
        return false;
    }
    return true;
}

std::string SteamGridDbKey() {
    {
        std::scoped_lock lock{g_mutex};
        if (g_key) {
            return *g_key;
        }
    }
    const std::string key(Trimmed(ReadKeyFile(kSteamGridDbFile)));
    std::scoped_lock lock{g_mutex};
    if (!g_key) {
        g_key = key;
    }
    return *g_key;
}

bool SetSteamGridDbKey(std::string_view key) {
    const std::string text(Trimmed(key));
    if (!WriteKeyFile(kSteamGridDbFile, text)) {
        return false;
    }
    std::vector<std::function<void()>> changed;
    {
        std::scoped_lock lock{g_mutex};
        g_key = text;
        changed = g_changed;
    }
    for (const auto& run : changed) {
        run();
    }
    return true;
}

void OnSteamGridDbKey(std::function<void()> changed) {
    std::scoped_lock lock{g_mutex};
    g_changed.push_back(std::move(changed));
}

} // namespace PSXR::VR::Online
