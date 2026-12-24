// SPDX-FileCopyrightText: 2026 Boto VR contributors, PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// Boto VR's UICommon/RomMSession.cpp (9c1a1418ce), function by function. PSXR's own: three
// consoles, games of several files (game_set.h), which folder a game goes to, and plain http
// for a server the player typed as one.

#include "vr/online/romm_session.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <initializer_list>
#include <mutex>
#include <optional>
#include <random>
#include <string_view>
#include <thread>

#ifndef _WIN32
#include <unistd.h>
#endif

#include "OnlineLibrary/RomM.h"
#include "vr/log.h"
#include "vr/online/game_set.h"
#include "vr/online/key_files.h"
#include "vr/online/online_http.h"
#include "vr/shell/game_scan.h"

namespace PSXR::VR::Online::RomM {

namespace {

namespace Api = OnlineLibrary::RomM;
namespace fs = std::filesystem;
using OnlineLibrary::ErrorCode;

struct Account {
    std::string server, token, device;
};

struct BrowseJob {
    bool sign_in = false;
    uint32_t serial = 0; ///< an older one than the newest is skipped
    int console = PS1;
    int page = 0;
    std::string search;
};

struct DownloadJob {
    Api::Rom rom;
    int console = PS1;
};

std::mutex g_mutex; ///< all of these
Host g_host;
Account g_account;
View g_view;
std::vector<Api::Rom> g_roms; ///< of the view's games
std::array<std::vector<int64_t>, ConsoleCount> g_platforms;
bool g_platforms_read = false;
int64_t g_download_id = 0;
std::deque<BrowseJob> g_browse_jobs;
std::deque<DownloadJob> g_download_jobs;
std::condition_variable g_wake;
std::thread g_browse_thread, g_download_thread;
bool g_running = false;

std::mutex g_toast_mutex; ///< held while it runs: SetToast({}) means it runs no more
std::function<void(const std::string&)> g_toast;

std::atomic<uint32_t> g_serial{0};
std::atomic_bool g_stop{false};
std::atomic_bool g_cancel_download{false};

/// With g_mutex.
void SaveAccount() {
    if (g_account.server.empty()) {
        WriteKeyFile(kRomMFile, {});
        return;
    }
    if (!WriteKeyFile(kRomMFile, g_account.server + '\n' + g_account.token + '\n' + g_account.device + '\n')) {
        VR_LOG_WARNING("online: %s could not be written", kRomMFile);
    }
}

std::string MakeDeviceName() {
    std::random_device random;
    std::string name = "psxr-";
    for (int i = 0; i < 32; i++) {
        name += "0123456789abcdef"[random() & 15];
    }
    return name;
}

const char* Describe(ErrorCode code) {
    switch (code) {
    case ErrorCode::NoConnection:
        return "The Server Does Not Answer";
    case ErrorCode::Unauthorized:
        return "Sign In Again";
    case ErrorCode::Forbidden:
        return "The Server Does Not Allow This";
    case ErrorCode::NotFound:
        return "Not Found on the Server";
    case ErrorCode::RateLimited:
        return "Too Many Requests: Try Again Later";
    case ErrorCode::DiskError:
        return "Could Not Write the File";
    case ErrorCode::Insecure:
        return "The Server Needs an https Address";
    case ErrorCode::InvalidInput:
        return "Not a Server Address";
    default:
        return "The Server's Answer Could Not Be Used";
    }
}

/// For the log: never the library's message, which may quote the server.
void LogFailure(const char* what, const OnlineLibrary::Error& error) {
    VR_LOG_INFO("online: %s: %s (HTTP %d)", what, Describe(error.code), error.http_status);
}

void Say(const std::string& text) {
    {
        std::scoped_lock lock{g_mutex};
        g_view.message = text;
        g_view.messages++;
    }
    std::scoped_lock lock{g_toast_mutex};
    if (g_toast) {
        g_toast(text);
    }
}

/// A server's text for a line on the screen: no control characters, not endless.
std::string Shown(std::string text) {
    std::erase_if(text, [](unsigned char c) { return c < 0x20 || c == 0x7F; });
    if (text.size() > 200) {
        std::size_t end = 200;
        while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) {
            end--;
        }
        text.resize(end);
    }
    return text;
}

/// A client for one job: it is not thread-safe.
OnlineLibrary::Result<Api::Client> MakeClient(const Account& account, uint32_t serial) {
    const auto http = [serial](const OnlineLibrary::HttpRequest& request) {
        OnlineLibrary::HttpRequest stoppable = request;
        stoppable.progress = [&request, serial](uint64_t done, uint64_t total) {
            return !g_stop && (serial == 0 || serial == g_serial) &&
                   (!request.progress || request.progress(done, total));
        };
        return OnlineRequest(stoppable);
    };
    auto client = Api::Client::Create(account.server, http, {.allow_plain_http = true});
    if (client && !account.token.empty()) {
        if (const auto status = client.value().SetToken(account.token); !status) {
            return status.error();
        }
    }
    return client;
}

Account GetAccount() {
    std::scoped_lock lock{g_mutex};
    return g_account;
}

/// With g_mutex.
void ForgetToken() {
    g_account.token.clear();
    g_view.signed_in = false;
    g_view.games.clear();
    g_view.total = 0;
    g_roms.clear();
    g_platforms_read = false;
    SaveAccount();
}

/// False: the program ends, or another job is the newest.
bool WaitFor(std::chrono::seconds time, uint32_t serial) {
    std::unique_lock lock{g_mutex};
    g_wake.wait_for(lock, time, [&] { return g_stop || serial != g_serial; });
    return !g_stop && serial == g_serial;
}

void SignIn(const BrowseJob& job) {
    Account account = GetAccount();
    account.token.clear();
    const auto finish = [&](const char* message) {
        {
            std::scoped_lock lock{g_mutex};
            if (job.serial != g_serial) {
                return;
            }
            g_view.connecting = false;
            g_view.code.clear();
            g_view.code_address.clear();
        }
        VR_LOG_INFO("online: sign-in: %s", message);
        Say(message);
    };

    auto client = MakeClient(account, job.serial);
    if (!client) {
        return finish(Describe(client.error().code));
    }
    Api::DeviceInfo device;
    device.client_device_identifier = account.device;
    device.name = "PSXR";
    device.client = "psxr";
    {
        std::scoped_lock lock{g_mutex};
        device.client_version = g_host.version.substr(0, 50);
    }
    const auto start = client.value().StartDeviceAuth(device, {"me.read", "roms.read", "platforms.read"});
    if (!start) {
        LogFailure("sign-in", start.error());
        return finish(Describe(start.error().code));
    }
    {
        std::scoped_lock lock{g_mutex};
        if (job.serial != g_serial) {
            return;
        }
        g_view.code = Shown(start.value().user_code);
        const std::string& url = start.value().verification_url;
        g_view.code_address = Shown(url.substr(0, url.find('?')));
    }

    using Clock = std::chrono::steady_clock;
    const auto end = Clock::now() + std::chrono::seconds(start.value().expires_in);
    uint32_t interval = start.value().interval;
    int failures = 0;
    while (Clock::now() < end) {
        if (!WaitFor(std::chrono::seconds(interval), job.serial)) {
            return;
        }
        const auto poll = client.value().PollDeviceAuth(start.value().device_code, interval);
        if (!poll) {
            // The player may be a while at it: one lost answer is not the end.
            if (poll.error().code == ErrorCode::NoConnection && ++failures < 5) {
                continue;
            }
            LogFailure("sign-in", poll.error());
            return finish(Describe(poll.error().code));
        }
        failures = 0;
        interval = poll.value().interval;
        switch (poll.value().state) {
        case Api::DevicePollState::Pending:
        case Api::DevicePollState::SlowDown:
            continue;
        case Api::DevicePollState::Denied:
            return finish("RomM Sign-In Refused");
        case Api::DevicePollState::Expired:
            return finish("The Code Ran Out");
        case Api::DevicePollState::Approved: {
            {
                std::scoped_lock lock{g_mutex};
                if (job.serial != g_serial) {
                    return;
                }
                g_account.token = poll.value().token.access_token;
                g_platforms_read = false;
                g_view.signed_in = true;
                SaveAccount();
            }
            return finish("Signed In to RomM");
        }
        }
    }
    finish("The Code Ran Out");
}

/// RomM's own names of the consoles (its supported platforms), the usual one first.
std::initializer_list<std::string_view> SlugsOf(int console) {
    static constexpr std::initializer_list<std::string_view> kPs1{"psx", "ps", "ps1", "playstation"};
    static constexpr std::initializer_list<std::string_view> kPs2{"ps2", "playstation-2"};
    static constexpr std::initializer_list<std::string_view> kPsp{"psp", "playstation-portable"};
    return console == PS1 ? kPs1 : console == PS2 ? kPs2 : kPsp;
}

std::string WithoutExtension(const std::string& name) {
    const auto dot = name.rfind('.');
    return dot == std::string::npos || dot == 0 ? name : name.substr(0, dot);
}

/// The folders a game may be in: the games folders and, where the scan goes below, theirs.
std::vector<std::string> PlacesOf(const std::vector<Folder>& folders) {
    std::vector<std::string> out;
    std::error_code ec;
    for (const Folder& folder : folders) {
        out.push_back(folder.path);
        if (!folder.below) {
            continue;
        }
        for (auto it = fs::directory_iterator(folder.path, fs::directory_options::skip_permission_denied, ec);
             !ec && it != fs::directory_iterator() && out.size() < 1000; it.increment(ec)) {
            if (it->is_directory(ec)) {
                out.push_back(it->path().string());
            }
        }
        ec.clear();
    }
    return out;
}

/// One file on the server that is an archive (.zip, .7z) with the game in it.
bool IsArchived(const Api::Rom& rom) {
    return !rom.multi_file && IsGameArchive(rom.fs_name);
}

bool IsPresent(const std::vector<std::string>& places, const Api::Rom& rom) {
    std::error_code ec;
    return std::any_of(places.begin(), places.end(), [&](const std::string& place) {
        const fs::path dir(place);
        if (IsArchived(rom)) {
            // Its folder; or, in a games folder whose subfolders are not looked in, its disc
            const std::string stem = WithoutExtension(rom.fs_name);
            static constexpr std::array<const char*, 9> kTypes{".cue", ".iso", ".chd", ".bin", ".img",
                                                               ".cso", ".zso", ".pbp", ".elf"};
            return fs::is_directory(dir / stem, ec) ||
                   std::any_of(kTypes.begin(), kTypes.end(),
                               [&](const char* type) { return fs::exists(dir / (stem + type), ec); });
        }
        if (!rom.multi_file) {
            return fs::exists(dir / rom.fs_name, ec);
        }
        if (fs::is_directory(dir / WithoutExtension(rom.fs_name), ec)) {
            return true;
        }
        // Beside the others (a games folder whose subfolders are not looked in).
        return !rom.files.empty() && OnlineLibrary::CheckFileName(rom.files[0].file_name) &&
               fs::exists(dir / rom.files[0].file_name, ec);
    });
}

std::vector<Folder> GameFolders() {
    std::function<std::vector<Folder>()> get;
    {
        std::scoped_lock lock{g_mutex};
        get = g_host.folders;
    }
    return get ? get() : std::vector<Folder>{};
}

void List(const BrowseJob& job) {
    const Account account = GetAccount();
    const auto fail = [&](const OnlineLibrary::Error& error) {
        LogFailure("list", error);
        std::scoped_lock lock{g_mutex};
        if (job.serial != g_serial) {
            return;
        }
        if (error.code == ErrorCode::Unauthorized) {
            ForgetToken();
        }
        g_view.loading = false;
        g_view.failure = Describe(error.code);
    };
    auto client = MakeClient(account, job.serial);
    if (!client) {
        return fail(client.error());
    }

    std::vector<int64_t> platforms;
    bool read = false;
    {
        std::scoped_lock lock{g_mutex};
        read = g_platforms_read;
        platforms = g_platforms[static_cast<std::size_t>(job.console)];
    }
    if (!read) {
        const auto all = client.value().ListPlatforms();
        if (!all) {
            return fail(all.error());
        }
        std::array<std::vector<int64_t>, ConsoleCount> found;
        for (int console = 0; console < ConsoleCount; console++) {
            for (const std::string_view slug : SlugsOf(console)) {
                for (const Api::Platform& p : all.value()) {
                    if ((p.slug == slug || p.fs_slug == slug) && found[static_cast<std::size_t>(console)].empty()) {
                        found[static_cast<std::size_t>(console)].push_back(p.id);
                    }
                }
            }
        }
        platforms = found[static_cast<std::size_t>(job.console)];
        std::scoped_lock lock{g_mutex};
        if (job.serial != g_serial) {
            return;
        }
        g_platforms = found;
        g_platforms_read = true;
    }

    Api::RomPage page;
    if (!platforms.empty()) {
        Api::RomQuery query;
        query.platform_id = platforms[0];
        query.search = job.search;
        query.limit = kPerPage;
        query.offset = static_cast<uint32_t>(job.page) * kPerPage;
        auto result = client.value().ListRoms(query);
        if (!result) {
            return fail(result.error());
        }
        page = std::move(result.value());
        if (page.items.size() > static_cast<std::size_t>(kPerPage)) {
            page.items.resize(kPerPage);
        }
    }

    std::vector<Game> games;
    const std::vector<std::string> places = PlacesOf(GameFolders());
    for (const Api::Rom& rom : page.items) {
        Game game{.name = Shown(rom.name.empty() ? rom.fs_name : rom.name), .size = rom.size_bytes};
        if (!OnlineLibrary::CheckFileName(rom.fs_name) ||
            (IsArchived(rom) ? !OnlineLibrary::CheckFileName(WithoutExtension(rom.fs_name))
                             : !rom.multi_file && !IsPlayableFile(rom.fs_name))) {
            game.state = Game::State::Unplayable;
        } else if (IsPresent(places, rom)) {
            game.state = Game::State::Present;
        }
        games.push_back(std::move(game));
    }
    std::scoped_lock lock{g_mutex};
    if (job.serial != g_serial) {
        return;
    }
    g_view.loading = false;
    g_view.failure.clear();
    g_view.total = static_cast<int>(std::min<uint64_t>(page.total, 1000000));
    g_view.games = std::move(games);
    g_roms = std::move(page.items);
}

struct Target {
    std::string path;
    bool below = false;  ///< its subfolders are looked in
    bool is_new = false; ///< not one of the games folders yet
};

bool Writable(const std::string& dir) {
#ifndef _WIN32
    return ::access(dir.c_str(), W_OK | X_OK) == 0;
#else
    std::error_code ec;
    return fs::is_directory(dir, ec);
#endif
}

/// Where a console's game goes: a games folder named for the console, else a folder below one
/// that is, else a new such folder below one, else a games folder named for no console, else
/// <data>/Games/<console>, added to them. A drive may be unplugged or read-only: skipped.
std::optional<Target> TargetFor(int console) {
    static constexpr std::array<Common::GameSystem, ConsoleCount> kSystems{
        Common::GameSystem::PS1, Common::GameSystem::PS2, Common::GameSystem::PSP};
    const Common::GameSystem system = kSystems[static_cast<std::size_t>(console)];
    std::error_code ec;
    std::vector<Folder> folders;
    for (const Folder& folder : GameFolders()) {
        if (fs::is_directory(folder.path, ec) && Writable(folder.path)) {
            folders.push_back(folder);
        }
    }
    for (const Folder& folder : folders) {
        if (Games::ConsoleOfFolder(folder.path) == system) {
            return Target{folder.path, folder.below, false};
        }
    }
    for (const Folder& folder : folders) {
        if (!folder.below || Games::ConsoleOfFolder(folder.path)) {
            continue;
        }
        for (auto it = fs::directory_iterator(folder.path, fs::directory_options::skip_permission_denied, ec);
             !ec && it != fs::directory_iterator(); it.increment(ec)) {
            const std::string path = it->path().string();
            if (it->is_directory(ec) && !it->path().filename().string().starts_with('.') &&
                Games::ConsoleOfFolder(path) == system && Writable(path)) {
                return Target{path, true, false};
            }
        }
        ec.clear();
    }
    for (const Folder& folder : folders) {
        if (Games::ConsoleOfFolder(folder.path)) {
            continue;
        }
        if (!folder.below) {
            return Target{folder.path, false, false};
        }
        const std::string path = (fs::path(folder.path) / kConsoleNames[console]).string();
        fs::create_directory(path, ec);
        if (fs::is_directory(path, ec)) {
            return Target{path, true, false};
        }
    }
    const std::string games = DataDir() + "Games";
    const std::string path = games + "/" + kConsoleNames[console];
    fs::create_directories(path, ec);
    if (!fs::is_directory(path, ec)) {
        return std::nullopt;
    }
    return Target{path, true, true};
}

void DownloadGame(const DownloadJob& job) {
    const auto finish = [&](const std::string& message, bool present) {
        {
            std::scoped_lock lock{g_mutex};
            g_view.is_downloading = false;
            g_view.unpacking = false;
            for (std::size_t i = 0; present && i < g_roms.size(); i++) {
                if (g_roms[i].id == job.rom.id) {
                    g_view.games[i].state = Game::State::Present;
                }
            }
            g_download_id = 0;
        }
        Say(message);
    };

    const auto target = TargetFor(job.console);
    if (!target) {
        return finish("Could Not Write the File", false);
    }
    // A set's zip, or the player's own archive, waits in a hidden folder there, which no scan
    // looks in. Of an archive nothing stays there but a game: a stop or an error starts it over.
    const std::string work = target->path + "/.psxr-" + std::to_string(job.rom.id);
    std::error_code ec;
    const bool archived = IsArchived(job.rom);
    const bool unpack = job.rom.multi_file || archived;
    Api::Rom rom = job.rom;
    if (archived) {
        // The server's hashes are of the game in it, not of the archive; its size and the
        // archive's own checksums tell a broken one.
        rom.sha1.clear();
        rom.md5.clear();
        rom.crc32.clear();
        const fs::space_info space = fs::space(target->path, ec);
        if (!ec && rom.size_bytes > space.available) {
            return finish("Could Not Write the File", false);
        }
        fs::remove_all(work, ec);
    }
    if (unpack) {
        fs::create_directory(work, ec);
        if (!fs::is_directory(work, ec)) {
            return finish("Could Not Write the File", false);
        }
    }
    auto client = MakeClient(GetAccount(), 0);
    if (!client) {
        return finish(Describe(client.error().code), false);
    }
    const auto result = client.value().DownloadRom(
        rom, unpack ? work : target->path, [&job](uint64_t done, uint64_t total) {
            if (total == 0) {
                total = job.rom.size_bytes;
            }
            if (total != 0) {
                std::scoped_lock lock{g_mutex};
                g_view.percent = static_cast<int>(std::min<uint64_t>(done * 100 / total, 100));
            }
            return !g_cancel_download && !g_stop;
        });
    if (!result) {
        LogFailure("download", result.error());
        if (archived) {
            fs::remove_all(work, ec);
        } else {
            fs::remove(work, ec); // when it is empty: a part stays, to go on from
        }
        return finish(result.error().code == ErrorCode::Cancelled ? "Download Stopped" : Describe(result.error().code),
                      false);
    }
    if (unpack) {
        {
            std::scoped_lock lock{g_mutex};
            g_view.unpacking = true;
            g_view.percent = 0;
        }
        GameSet set;
        set.archive = result.value().path;
        set.work = work;
        set.flat = !target->below;
        set.target = set.flat ? target->path : target->path + "/" + WithoutExtension(job.rom.fs_name);
        // A little over what the server says it holds (its playlist); two full DVDs unsaid.
        // An archive: the same two DVDs, or a PS1 game's or a PSP's discs with room to spare.
        set.max_bytes = archived ? (job.console == PS2 ? 18ull : 5ull) << 30
                        : job.rom.size_bytes > 0 ? job.rom.size_bytes + (16u << 20)
                                                 : 18ull << 30;
        set.own_playlists = archived;
        for (const Api::RomFile& file : job.rom.files) {
            set.listed.push_back(file.file_name);
        }
        std::atomic_int percent{0};
        std::atomic_bool done{false};
        // The unpacker tells only its percentage: shown from here, and Cancel passed on.
        std::atomic_bool cancel{false};
        std::thread watch([&] {
            while (!done) {
                cancel = g_cancel_download || g_stop;
                {
                    std::scoped_lock lock{g_mutex};
                    g_view.percent = percent;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
        });
        const SetResult installed = InstallGameSet(set, &cancel, &percent);
        done = true;
        watch.join();
        // A set's zip stays only for a full disk or a Cancel: the next time starts with it.
        if (archived || (installed != SetResult::Disk && installed != SetResult::Cancelled)) {
            fs::remove_all(work, ec);
        }
        switch (installed) {
        case SetResult::Installed:
            break;
        case SetResult::Cancelled:
            return finish("Download Stopped", false);
        case SetResult::Disk:
            return finish("Could Not Write the File", false);
        case SetResult::Exists:
            return finish("A File with This Name Is There", false);
        case SetResult::Unusable:
            return finish("This Game's Files Could Not Be Used", false);
        }
    }
    VR_LOG_INFO("online: a %s game downloaded%s", kConsoleNames[job.console],
                unpack ? " and unpacked" : "");
    finish("Downloaded: " + Shown(job.rom.name.empty() ? job.rom.fs_name : job.rom.name), true);
    Host host;
    {
        std::scoped_lock lock{g_mutex};
        host = g_host;
    }
    if (target->is_new && host.add_folder) {
        host.add_folder(DataDir() + "Games");
    } else if (host.rescan) {
        host.rescan();
    }
}

template <typename Job>
void Worker(std::deque<Job>& jobs, void (*run)(const Job&)) {
    for (;;) {
        Job job;
        {
            std::unique_lock lock{g_mutex};
            g_wake.wait(lock, [&] { return g_stop || !jobs.empty(); });
            if (g_stop) {
                return;
            }
            job = std::move(jobs.front());
            jobs.pop_front();
        }
        run(job);
    }
}

} // namespace

std::string HostName(const std::string& address) {
    const auto scheme = address.find("://");
    const std::string rest = scheme == std::string::npos ? address : address.substr(scheme + 3);
    return rest.substr(0, rest.find('/'));
}

void Init(Host host) {
    Shutdown();
    const std::string text = ReadKeyFile(kRomMFile);
    std::vector<std::string> lines;
    for (std::size_t at = 0; at < text.size();) {
        const std::size_t end = std::min(text.find('\n', at), text.size());
        lines.emplace_back(Trimmed(std::string_view(text).substr(at, end - at)));
        at = end + 1;
    }
    lines.resize(std::max<std::size_t>(lines.size(), 3));
    std::scoped_lock lock{g_mutex};
    g_stop = false;
    g_cancel_download = false;
    g_host = std::move(host);
    g_account = {lines[0], lines[1], lines[2]};
    if (g_account.device.empty()) {
        g_account.device = MakeDeviceName();
    }
    g_view = {};
    g_view.server = HostName(g_account.server);
    g_view.signed_in = !g_account.server.empty() && !g_account.token.empty();
    g_roms.clear();
    g_platforms_read = false;
    g_browse_jobs.clear();
    g_download_jobs.clear();
    g_browse_thread = std::thread([] {
        Worker<BrowseJob>(g_browse_jobs, [](const BrowseJob& job) {
            if (job.serial == g_serial) {
                job.sign_in ? SignIn(job) : List(job);
            }
        });
    });
    g_download_thread = std::thread([] { Worker<DownloadJob>(g_download_jobs, DownloadGame); });
    g_running = true;
    VR_LOG_INFO("online: RomM: %s", g_view.server.empty() ? "no server"
                                    : g_view.signed_in    ? "a server, signed in"
                                                          : "a server, not signed in");
}

void Shutdown() {
    {
        std::scoped_lock lock{g_mutex};
        if (!g_running) {
            return;
        }
        g_running = false;
        g_stop = true;
        g_wake.notify_all();
    }
    g_browse_thread.join();
    g_download_thread.join();
}

bool Running() {
    std::scoped_lock lock{g_mutex};
    return g_running;
}

void SetToast(std::function<void(const std::string& text)> toast) {
    std::scoped_lock lock{g_toast_mutex};
    g_toast = std::move(toast);
}

void AddCoverKey(const std::string& key) {
    Say(SetSteamGridDbKey(key) ? "SteamGridDB Key Saved" : "SteamGridDB Key Not Saved");
}

namespace {

void StartSignIn() {
    std::scoped_lock lock{g_mutex};
    if (g_account.server.empty() || !g_running) {
        return;
    }
    BrowseJob job;
    job.sign_in = true;
    job.serial = ++g_serial;
    g_view.connecting = true;
    g_view.loading = false;
    g_view.code.clear();
    g_view.code_address.clear();
    g_browse_jobs.push_back(std::move(job));
    g_wake.notify_all();
}

} // namespace

void SetServer(const std::string& typed) {
    std::string server;
    if (std::string address{Trimmed(typed)}; !address.empty()) {
        // Without http:// or https:// a server at home is http (it rarely has a certificate).
        if (address.find("://") == std::string::npos && IsHomeAddress(address)) {
            address = "http://" + address;
        }
        const auto normal = OnlineLibrary::NormalizeServerUrl(address, {.allow_plain_http = true});
        if (!normal) {
            Say(Describe(normal.error().code));
            return;
        }
        server = normal.value();
    }
    g_cancel_download = true;
    {
        std::scoped_lock lock{g_mutex};
        ++g_serial;
        g_account.server = server;
        ForgetToken();
        const bool downloading = g_view.is_downloading;
        const View old = g_view;
        g_view = {};
        g_view.is_downloading = downloading;
        g_view.unpacking = old.unpacking;
        g_view.message = old.message;
        g_view.messages = old.messages;
        g_view.console = old.console;
        g_view.server = HostName(server);
        g_wake.notify_all();
    }
    if (!server.empty()) {
        StartSignIn();
    }
}

void ToggleSignIn() {
    {
        std::scoped_lock lock{g_mutex};
        if (g_view.connecting) {
            ++g_serial;
            g_view.connecting = false;
            g_view.code.clear();
            g_view.code_address.clear();
            g_wake.notify_all();
            return;
        }
    }
    StartSignIn();
}

void SignOut() {
    g_cancel_download = true;
    std::scoped_lock lock{g_mutex};
    ++g_serial;
    g_view.loading = false;
    g_view.failure.clear();
    ForgetToken();
    g_wake.notify_all();
}

void Browse(int console, int page, const std::string& search) {
    BrowseJob job;
    job.console = std::clamp(console, 0, ConsoleCount - 1);
    job.page = std::max(page, 0);
    job.search = search;
    std::scoped_lock lock{g_mutex};
    if (!g_view.signed_in || !g_running) {
        return;
    }
    job.serial = ++g_serial;
    g_view.console = job.console;
    g_view.page = job.page;
    g_view.search = search;
    g_view.loading = true;
    g_view.failure.clear();
    g_view.games.clear();
    g_roms.clear();
    g_browse_jobs.push_back(std::move(job));
    g_wake.notify_all();
}

void Download(int index) {
    std::scoped_lock lock{g_mutex};
    if (!g_running || g_view.is_downloading || index < 0 || index >= static_cast<int>(g_roms.size()) ||
        g_view.games[static_cast<std::size_t>(index)].state != Game::State::Ready) {
        return;
    }
    DownloadJob job;
    job.rom = g_roms[static_cast<std::size_t>(index)];
    job.console = g_view.console;
    g_download_id = job.rom.id;
    g_view.is_downloading = true;
    g_view.unpacking = false;
    g_view.percent = 0;
    g_cancel_download = false;
    g_download_jobs.push_back(std::move(job));
    g_wake.notify_all();
}

void CancelDownload() {
    g_cancel_download = true;
}

View GetView() {
    std::scoped_lock lock{g_mutex};
    View view = g_view;
    for (std::size_t i = 0; view.is_downloading && i < g_roms.size(); i++) {
        if (g_roms[i].id == g_download_id) {
            view.downloading = static_cast<int>(i);
        }
    }
    return view;
}

} // namespace PSXR::VR::Online::RomM
