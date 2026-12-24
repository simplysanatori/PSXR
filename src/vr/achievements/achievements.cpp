// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "vr/achievements/achievements.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string_view>
#include <thread>

#include <rc_client.h>
#include <rc_consoles.h>
#include <rc_error.h>

#include "vr/achievements/achievement_words.h"
#include "vr/audio/play_wav.h"
#include "vr/covers/cover_png.h"
#include "vr/log.h"
#include "vr/mods/http.h"
#include "vr/online/key_files.h"
#include "vr/online/online_http.h"
#include "vr/settings_keys.h"
#include "vr/settings_store.h"

namespace PSXR::VR::Achievements {

namespace {

using Clock = std::chrono::steady_clock;

constexpr const char* kKeyFile = "RetroAchievements.key"; // the user name, then the token
constexpr int kWorkers = 2; ///< besides the one that keeps the time and the view
constexpr uint32_t kMaxAnswer = 16u << 20;
constexpr uint32_t kMaxBadge = 1u << 20;
constexpr auto kNoFrames = std::chrono::milliseconds(250); ///< without a frame the threads run rc_client_idle
constexpr auto kProgressEvery = std::chrono::seconds(10);
/// rc_client.c RC_CLIENT_ACHIEVEMENT_WARNING_ID: the server's word to the player about the program,
/// sent as an achievement that unlocks at once. rcheevos neither counts nor reports it.
constexpr uint32_t kWarningId = 101000001;
constexpr char kMagic[8] = {'P', 'S', 'X', 'R', 'A', 'C', 'H', '1'};

// rc_client is built without its own locks (RC_NO_THREADS): every call to it holds this one. Its
// callbacks run under it too, so nothing below waits for the network or a file while holding it.
std::recursive_mutex g_client_mutex;
rc_client_t* g_client = nullptr; // and everything of the game, down to `g_progress_shown`:
bool g_logging_in = false;
bool g_has_game = false;
Game g_game;
uint32_t g_serial = 0;       ///< one up for each game: an answer for the one before is dropped
bool g_hash_asked = false;
bool g_hash_known = false;
bool g_memory_ready = false; ///< a frame ran
bool g_load_asked = false;
bool g_loading = false;
std::string g_failure;
std::optional<std::vector<uint8_t>> g_waiting_progress; ///< of a state loaded while the set was not there
bool g_was_hardcore = false; ///< the game that stopped was in Hardcore Mode
Clock::time_point g_last_frame;
Clock::time_point g_progress_shown;
bool g_view_dirty = false;
Clock::time_point g_view_made;

std::atomic<bool> g_hardcore{false};
std::atomic<bool> g_view_asked{false};

std::mutex g_view_mutex;
std::shared_ptr<const View> g_view = std::make_shared<const View>();

std::mutex g_account_mutex;
std::string g_user, g_token;
std::string g_message;
uint32_t g_messages = 0;

std::mutex g_notice_mutex;
std::function<void(const Notice&)> g_notice;

std::mutex g_job_mutex;
std::condition_variable g_job_cv, g_keeper_cv;
std::deque<std::function<void()>> g_jobs;
std::vector<std::thread> g_threads;
std::atomic<bool> g_stop{false};
std::atomic<bool> g_running{false};

Host g_host;
std::string g_user_agent;
int g_subscription = 0;

bool Setting(const char* key, bool fallback) {
    return g_host.settings ? g_host.settings->GetBool(key, fallback) : fallback;
}
bool Enabled() { return Setting(Keys::kAchievements, Keys::kAchievementsDefault); }

void AddJob(std::function<void()> job) {
    {
        std::scoped_lock lock{g_job_mutex};
        g_jobs.push_back(std::move(job));
    }
    g_job_cv.notify_one();
}

std::pair<std::string, std::string> Account() {
    std::scoped_lock lock{g_account_mutex};
    return {g_user, g_token};
}

/// Text from the server for one line on the screen.
std::string Shown(const char* text) {
    std::string out = text ? text : "";
    std::replace_if(out.begin(), out.end(), [](unsigned char c) { return c < 0x20 || c == 0x7f; }, ' ');
    if (out.size() > 300) {
        std::size_t end = 300;
        while (end > 0 && (static_cast<unsigned char>(out[end]) & 0xC0) == 0x80) {
            end--;
        }
        out.resize(end);
    }
    return out;
}

// ---- What is shown ----

void MakeView() {
    auto v = std::make_shared<View>();
    {
        std::scoped_lock lock{g_account_mutex};
        v->user = g_token.empty() ? std::string() : g_user;
        v->message = g_message;
        v->messages = g_messages;
    }
    v->enabled = Enabled();
    {
        std::scoped_lock lock{g_client_mutex};
        g_view_dirty = false;
        g_view_made = Clock::now();
        v->signing_in = g_logging_in;
        v->playing = g_has_game;
        v->loading = g_loading;
        v->hardcore = g_hardcore;
        v->failure = g_failure;
        const rc_client_game_t* game = g_client ? rc_client_get_game_info(g_client) : nullptr;
        if (game && game->id != 0 && rc_client_is_game_loaded(g_client)) {
            v->game = Shown(game->title);
            rc_client_user_game_summary_t s;
            rc_client_get_user_game_summary(g_client, &s);
            v->unlocked = static_cast<int>(s.num_unlocked_achievements);
            v->total = static_cast<int>(s.num_core_achievements);
            v->points_unlocked = static_cast<int>(s.points_unlocked);
            v->points = static_cast<int>(s.points_core);
            const bool unofficial = Setting(Keys::kAchievementsUnofficial, false);
            rc_client_achievement_list_t* list = rc_client_create_achievement_list(
                g_client,
                unofficial ? RC_CLIENT_ACHIEVEMENT_CATEGORY_CORE_AND_UNOFFICIAL : RC_CLIENT_ACHIEVEMENT_CATEGORY_CORE,
                RC_CLIENT_ACHIEVEMENT_LIST_GROUPING_LOCK_STATE);
            for (const bool unlocked : {false, true}) {
                for (uint32_t b = 0; list && b < list->num_buckets; b++) {
                    const rc_client_achievement_bucket_t& bucket = list->buckets[b];
                    if ((bucket.bucket_type == RC_CLIENT_ACHIEVEMENT_BUCKET_UNLOCKED) != unlocked) {
                        continue;
                    }
                    for (uint32_t i = 0; i < bucket.num_achievements; i++) {
                        const rc_client_achievement_t& a = *bucket.achievements[i];
                        if (a.id >= kWarningId) {
                            continue;
                        }
                        v->list.push_back({.id = a.id,
                                           .title = Shown(a.title),
                                           .description = Shown(a.description),
                                           .points = a.points,
                                           .unlocked = unlocked,
                                           .unsupported = bucket.bucket_type == RC_CLIENT_ACHIEVEMENT_BUCKET_UNSUPPORTED,
                                           .progress = unlocked ? std::string() : Shown(a.measured_progress)});
                    }
                }
            }
            if (list) {
                rc_client_destroy_achievement_list(list);
            }
        }
    }
    std::scoped_lock lock{g_view_mutex};
    if (!(*g_view == *v)) {
        g_view = std::move(v);
    }
}

void Show(Notice notice) {
    std::function<void(const Notice&)> show;
    {
        std::scoped_lock lock{g_notice_mutex};
        show = g_notice;
    }
    VR_LOG_INFO("achievements: notice \"%s\"%s%s%s", notice.title.c_str(), notice.detail.empty() ? "" : ", \"",
                notice.detail.c_str(), notice.detail.empty() ? "" : "\"");
    if (show) {
        show(notice);
    }
}

/// About the login or the mode: shown whatever Pop-Ups says, and on the pages.
void Say(const char* text) {
    {
        std::scoped_lock lock{g_account_mutex};
        g_message = text;
        g_messages++;
    }
    MakeView();
    Show({.kind = Notice::Kind::Message, .title = text, .detail = {}, .badge = {}});
}

/// With its badge once that is here (or can't be).
void ShowWithBadge(Notice notice, const char* url) {
    if (!Setting(Keys::kAchievementPopUps, Keys::kAchievementPopUpsDefault)) {
        return;
    }
    if (!url || !*url) {
        Show(std::move(notice));
        return;
    }
    AddJob([notice = std::move(notice), url = std::string(url)]() mutable {
        Mods::Http::Request http;
        http.url = url;
        http.user_agent = g_user_agent;
        http.max_bytes = kMaxBadge;
        http.connect_timeout_s = 3;
        http.timeout_s = 5;
        http.cancel = &g_stop;
        const int port = Online::TestPort(url);
        http.loopback_port = std::max(port, 0);
        if (port >= 0) {
            const Mods::Http::Reply reply = Mods::Http::Get(http);
            if (reply.status == 200) {
                if (auto image = Covers::DecodePng(reply.body)) {
                    notice.badge = std::make_shared<const FrameXr::Menu::GameIcon>(std::move(*image));
                }
            }
        }
        Show(std::move(notice));
    });
}

// ---- rc_client's own ----

uint32_t OnRead(uint32_t address, uint8_t* out, uint32_t bytes, rc_client_t*) {
    return g_has_game && g_game.read ? g_game.read(address, out, bytes) : 0;
}

void OnLog(const char* message, const rc_client_t*) {
    // Not who plays (rc_client.c's three lines with the name in them).
    const std::string_view text = message ? message : "";
    if (text.starts_with("Attempting to log in ")) {
        VR_LOG_INFO("achievements: signing in");
        return;
    }
    if (text.ends_with(" logged in successfully") || (text.starts_with("Logging ") && text.ends_with(" out"))) {
        VR_LOG_INFO("achievements: %s", text.ends_with("out") ? "signing out" : "signed in");
        return;
    }
    VR_LOG_INFO("achievements: %.*s", static_cast<int>(text.size()), text.data());
}

/// Under the client's lock: the request is copied and sent on a thread of the session's.
void OnServerCall(const rc_api_request_t* request, rc_client_server_callback_t callback, void* data, rc_client_t*) {
    Mods::Http::Request http;
    http.url = request->url ? request->url : "";
    http.post = request->post_data != nullptr;
    http.post_body = request->post_data ? request->post_data : "";
    if (http.post && request->content_type) {
        http.headers.emplace_back("Content-Type", request->content_type);
    }
    http.user_agent = g_user_agent;
    http.max_bytes = kMaxAnswer;
    http.connect_timeout_s = 5;
    http.timeout_s = 30;
    AddJob([http = std::move(http), callback, data]() mutable {
        const bool counts = http.post_body.find("r=awardachievement") != std::string::npos ||
                            http.post_body.find("r=submitlbentry") != std::string::npos;
        if (g_stop && counts) {
            http.timeout_s = 5; // the program is closing
        } else {
            http.cancel = &g_stop;
        }
        const int port = Online::TestPort(http.url);
        http.loopback_port = std::max(port, 0);
        Mods::Http::Reply reply;
        if (port >= 0) {
            reply = Mods::Http::Get(http);
        }
        std::fill(http.post_body.begin(), http.post_body.end(), '\0'); // a password may be in it
        rc_api_server_response_t answer{};
        answer.body = reply.body.data();
        answer.body_length = reply.body.size();
        answer.http_status_code =
            reply.status > 0 && reply.error.empty() ? reply.status : RC_API_SERVER_RESPONSE_RETRYABLE_CLIENT_ERROR;
        std::scoped_lock lock{g_client_mutex};
        callback(&answer, data);
    });
}

void SetHardcore(bool on) {
    if (g_hardcore == on) {
        return;
    }
    g_hardcore = on;
    VR_LOG_INFO("achievements: Hardcore Mode %s", on ? "on" : "off");
    if (g_client) {
        rc_client_set_hardcore_enabled(g_client, on);
    }
    if (g_host.hardcore_changed) {
        g_host.hardcore_changed(on);
    }
    g_view_dirty = true;
}

void OnEvent(const rc_client_event_t* event, rc_client_t* client) {
    const rc_client_achievement_t* a = event->achievement;
    const rc_client_leaderboard_t* l = event->leaderboard;
    const auto board = [l](const char* what) {
        if (Setting(Keys::kAchievementPopUps, Keys::kAchievementPopUpsDefault)) {
            const std::string value = Shown(l->tracker_value);
            Show({.kind = Notice::Kind::Leaderboard,
                  .title = Shown(l->title),
                  .detail = value.empty() ? std::string(what) : std::string(what) + ", " + value,
                  .badge = {}});
        }
    };
    switch (event->type) {
    case RC_CLIENT_EVENT_ACHIEVEMENT_TRIGGERED:
        g_view_dirty = true;
        if (a->id >= kWarningId) {
            Show({.kind = Notice::Kind::Message, .title = Shown(a->title), .detail = Shown(a->description), .badge = {}});
            break;
        }
        VR_LOG_INFO("achievements: %u unlocked, %u points%s", a->id, a->points, g_hardcore ? ", hardcore" : "");
        ShowWithBadge({.kind = Notice::Kind::Unlocked,
                       .title = Shown(a->title),
                       .detail = std::string(Words::kUnlocked) + ", " + Words::Points(static_cast<int>(a->points)),
                       .badge = {}},
                      a->badge_url);
        if (Setting(Keys::kAchievementSound, Keys::kAchievementSoundDefault) && HasUnlockSound()) {
            Audio::PlayWav(g_host.unlock_sound, g_host.settings);
        }
        break;
    case RC_CLIENT_EVENT_GAME_COMPLETED: {
        const rc_client_game_t* game = rc_client_get_game_info(client);
        ShowWithBadge({.kind = Notice::Kind::Unlocked,
                       .title = Shown(game ? game->title : ""),
                       .detail = g_hardcore ? Words::kMastered : Words::kCompleted,
                       .badge = {}},
                      game ? game->badge_url : nullptr);
        break;
    }
    case RC_CLIENT_EVENT_ACHIEVEMENT_PROGRESS_INDICATOR_SHOW:
    case RC_CLIENT_EVENT_ACHIEVEMENT_PROGRESS_INDICATOR_UPDATE:
        g_view_dirty = true;
        if (Clock::now() - g_progress_shown >= kProgressEvery) {
            g_progress_shown = Clock::now();
            ShowWithBadge({.kind = Notice::Kind::Progress,
                           .title = Shown(a->title),
                           .detail = Shown(a->measured_progress),
                           .badge = {}},
                          a->badge_locked_url);
        }
        break;
    case RC_CLIENT_EVENT_LEADERBOARD_STARTED:
        board(Words::kLeaderboardStarted);
        break;
    case RC_CLIENT_EVENT_LEADERBOARD_FAILED:
        board(Words::kLeaderboardFailed);
        break;
    case RC_CLIENT_EVENT_LEADERBOARD_SUBMITTED:
        board(Words::kLeaderboardSubmitted);
        break;
    case RC_CLIENT_EVENT_DISCONNECTED:
        Say(Words::kUnlockWaits);
        break;
    case RC_CLIENT_EVENT_RECONNECTED:
        Say(Words::kUnlockSent);
        break;
    case RC_CLIENT_EVENT_SERVER_ERROR:
        VR_LOG_WARNING("achievements: the server refused %s", event->server_error ? event->server_error->api : "a request");
        break;
    default: // the trackers and challenge badges aren't drawn; RESET is ours (GameReset)
        break;
    }
}

// ---- Signing in and the game's set ----

void LoadIfReady();

void Forget() {
    {
        std::scoped_lock lock{g_account_mutex};
        std::fill(g_token.begin(), g_token.end(), '\0');
        g_token.clear();
        g_user.clear();
    }
    Online::WriteKeyFile(kKeyFile, {});
}

/// The set can't come: no hardcore rules without it.
void NoSet(const char* why) {
    g_loading = false;
    g_failure = why;
    g_waiting_progress.reset();
    SetHardcore(false);
    g_view_dirty = true;
}

void OnToken(int result, const char*, rc_client_t*, void*) {
    if (result == RC_ABORTED) {
        return; // signed out meanwhile
    }
    g_logging_in = false;
    if (result == RC_OK) {
        LoadIfReady();
        g_view_dirty = true;
        return;
    }
    VR_LOG_INFO("achievements: sign-in with the kept token failed (%d)", result);
    const bool refused = result == RC_INVALID_CREDENTIALS || result == RC_EXPIRED_TOKEN || result == RC_ACCESS_DENIED;
    if (refused) {
        Forget();
    }
    NoSet(refused ? Words::kSignInAgain : Words::kNoAnswer);
    Say(refused ? Words::kSignInAgain : Words::kNoAnswer);
}

void OnPassword(int result, const char*, rc_client_t* client, void*) {
    if (result == RC_ABORTED) {
        return;
    }
    g_logging_in = false;
    if (result != RC_OK) {
        VR_LOG_INFO("achievements: sign-in failed (%d)", result);
        g_view_dirty = true;
        Say(result == RC_INVALID_CREDENTIALS ? Words::kWrongPassword : Words::kCouldNotSignIn);
        return;
    }
    const rc_client_user_t* user = rc_client_get_user_info(client);
    {
        std::scoped_lock lock{g_account_mutex};
        g_user = user->username;
        g_token = user->token;
    }
    if (!Online::WriteKeyFile(kKeyFile, std::string(user->username) + "\n" + user->token + "\n")) {
        VR_LOG_WARNING("achievements: %s could not be written: signed in until the program closes", kKeyFile);
    }
    if (g_host.settings) {
        g_host.settings->Set(Keys::kAchievements, true);
    }
    Say(Words::kSignedIn);
    if (!rc_client_is_game_loaded(client)) {
        g_load_asked = false; // it may have failed before
    }
    LoadIfReady();
}

void OnGameLoaded(int result, const char*, rc_client_t* client, void* serial) {
    if (static_cast<uint32_t>(reinterpret_cast<std::uintptr_t>(serial)) != g_serial || result == RC_ABORTED) {
        return;
    }
    g_loading = false;
    g_view_dirty = true;
    if (result != RC_OK) {
        VR_LOG_INFO("achievements: no set (%d)", result);
        if (result == RC_INVALID_CREDENTIALS || result == RC_EXPIRED_TOKEN || result == RC_ACCESS_DENIED) {
            Forget();
            rc_client_logout(client);
            NoSet(Words::kSignInAgain);
            Say(Words::kSignInAgain);
        } else {
            NoSet(result == RC_NO_GAME_LOADED ? "" : Words::kNoAnswer);
        }
        return;
    }
    const auto progress = std::exchange(g_waiting_progress, std::nullopt);
    MakeView();
    const std::shared_ptr<const View> v = GetView();
    const bool boards = rc_client_has_leaderboards(client) != 0;
    if (v->total == 0 && !boards) {
        SetHardcore(false); // nothing to earn
    }
    if (progress) {
        LoadProgress(*progress);
    }
    const rc_client_game_t* game = rc_client_get_game_info(client);
    if (v->total > 0) {
        ShowWithBadge({.kind = Notice::Kind::Game,
                       .title = v->game,
                       .detail = Words::Count(v->unlocked, v->total) +
                                 (g_hardcore ? std::string(", ") + Words::kHardcore : std::string()),
                       .badge = {}},
                      game->badge_url);
    }
}

/// Under the client's lock, asked again as each step is done: the hash, a frame, the sign-in.
void LoadIfReady() {
    if (!g_client || !g_has_game || g_load_asked || !Enabled()) {
        return;
    }
    const auto [user, token] = Account();
    if (token.empty()) {
        return;
    }
    if (!g_hash_asked) {
        // Up to 64 MB of the disc: read only when it is of use, and not on this thread.
        g_hash_asked = true;
        AddJob([console = g_game.console, path = g_game.path] {
            std::string why;
            std::string hash = GameHash(console, path, &why);
            VR_LOG_INFO("achievements: the game's hash: %s", hash.empty() ? why.c_str() : hash.c_str());
            std::scoped_lock client{g_client_mutex};
            if (g_has_game && path == g_game.path) {
                g_game.hash = std::move(hash);
                g_hash_known = true;
                LoadIfReady();
            }
        });
    }
    if (!g_hash_known || !g_memory_ready) {
        return;
    }
    if (g_logging_in) {
        g_loading = true;
        return;
    }
    if (!rc_client_get_user_info(g_client)) {
        g_logging_in = true;
        g_loading = true;
        g_view_dirty = true;
        rc_client_begin_login_with_token(g_client, user.c_str(), token.c_str(), OnToken, nullptr);
        return;
    }
    g_load_asked = true;
    if (g_game.hash.empty()) {
        NoSet(Words::kNoFile);
        return;
    }
    g_loading = true;
    g_failure.clear();
    g_view_dirty = true;
    rc_client_set_encore_mode_enabled(g_client, Setting(Keys::kAchievementsEncore, false));
    rc_client_set_unofficial_enabled(g_client, Setting(Keys::kAchievementsUnofficial, false));
    rc_client_set_spectator_mode_enabled(g_client, Setting(Keys::kAchievementsSpectator, false));
    rc_client_set_hardcore_enabled(g_client, g_hardcore);
    rc_client_begin_load_game(g_client, g_game.hash.c_str(), OnGameLoaded,
                              reinterpret_cast<void*>(static_cast<std::uintptr_t>(g_serial)));
}

/// Under the client's lock: the set goes, the game stays.
void DropSet() {
    g_serial++;
    g_load_asked = false;
    g_loading = false;
    g_failure.clear();
    g_waiting_progress.reset();
    if (g_client) {
        rc_client_unload_game(g_client);
    }
    g_view_dirty = true;
}

void OnSetting(const std::string& key, const SettingValue&) {
    if (key != Keys::kAchievements && key != Keys::kAchievementsHardcore) {
        return;
    }
    bool say_next = false;
    {
        std::scoped_lock lock{g_client_mutex};
        if (key == Keys::kAchievements && !Enabled()) {
            SetHardcore(false);
            DropSet();
        } else if (key == Keys::kAchievements) {
            LoadIfReady();
        } else if (!HardcoreWanted()) {
            SetHardcore(false);
        } else {
            say_next = g_has_game && !g_hardcore;
        }
    }
    MakeView();
    if (say_next) {
        Say(Words::kHardcoreNext);
    }
}

void Worker() {
    std::unique_lock lock{g_job_mutex};
    for (;;) {
        g_job_cv.wait(lock, [] { return !g_jobs.empty() || g_stop; });
        if (g_jobs.empty()) {
            return; // stopped, and nothing left to answer
        }
        const auto job = std::move(g_jobs.front());
        g_jobs.pop_front();
        lock.unlock();
        job();
        lock.lock();
    }
}

void Keeper() {
    std::unique_lock lock{g_job_mutex};
    while (!g_stop) {
        g_keeper_cv.wait_for(lock, std::chrono::milliseconds(100), [] { return g_stop.load(); });
        lock.unlock();
        bool dirty = false;
        {
            // Paused, or no game: what waits for its time (the ping, an unlock sent again).
            std::scoped_lock client{g_client_mutex};
            const auto now = Clock::now();
            if (now - g_last_frame > kNoFrames) {
                rc_client_idle(g_client);
            }
            // The page is open: the measured progress each second.
            dirty = g_view_dirty || (g_has_game && now - g_view_made > std::chrono::seconds(1) && g_view_asked.exchange(false));
        }
        if (dirty) {
            MakeView();
        }
        lock.lock();
    }
}

} // namespace

std::string UserAgent(const std::string& version) {
    std::string clean;
    for (const char c : version) {
        const bool plain = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' ||
                           c == '-' || c == '_';
        clean += plain ? c : '-';
    }
    char clause[64] = {};
    rc_client_get_user_agent_clause(g_client, clause, sizeof(clause));
#if defined(_WIN32)
    constexpr const char* kSystem = "Windows";
#elif defined(__ANDROID__)
    constexpr const char* kSystem = "Android";
#elif defined(__APPLE__)
    constexpr const char* kSystem = "macOS";
#else
    constexpr const char* kSystem = "Linux";
#endif
    return "PSXR/" + (clean.empty() ? std::string("0") : clean) + " (" + kSystem + ") " + clause;
}

void Init(Host host) {
    if (g_running) {
        return;
    }
    g_host = std::move(host);
    g_user_agent = UserAgent(g_host.version);
    {
        const std::string text = Online::ReadKeyFile(kKeyFile);
        const std::size_t line = text.find('\n');
        std::scoped_lock lock{g_account_mutex};
        g_user = line == std::string::npos ? std::string() : std::string(Online::Trimmed(text.substr(0, line)));
        g_token = line == std::string::npos ? std::string() : std::string(Online::Trimmed(text.substr(line + 1)));
        if (g_user.empty() || g_token.empty()) {
            g_user.clear();
            g_token.clear();
        }
    }
    {
        std::scoped_lock lock{g_client_mutex};
        g_client = rc_client_create(OnRead, OnServerCall);
        rc_client_enable_logging(g_client, RC_CLIENT_LOG_LEVEL_INFO, OnLog);
        rc_client_set_event_handler(g_client, OnEvent);
        rc_client_set_hardcore_enabled(g_client, 0);
    }
    if (g_host.settings) {
        g_subscription = g_host.settings->Subscribe("", OnSetting);
    }
    g_stop = false;
    g_threads.emplace_back(Keeper);
    for (int i = 0; i < kWorkers; i++) {
        g_threads.emplace_back(Worker);
    }
    g_running = true;
    MakeView();
    VR_LOG_INFO("achievements: %s, %s", g_user_agent.c_str(), GetView()->user.empty() ? "signed out" : "signed in");
}

void Shutdown() {
    if (!g_running) {
        return;
    }
    if (g_host.settings && g_subscription) {
        g_host.settings->Unsubscribe(g_subscription);
    }
    g_subscription = 0;
    SetNotice({});
    GameStopped();
    {
        std::scoped_lock lock{g_job_mutex};
        g_stop = true;
    }
    g_job_cv.notify_all();
    g_keeper_cv.notify_all();
    for (std::thread& t : g_threads) {
        t.join();
    }
    g_threads.clear();
    std::scoped_lock lock{g_client_mutex};
    rc_client_destroy(g_client);
    g_client = nullptr;
    g_logging_in = false;
    g_running = false;
    g_host = {};
}

SettingsStore* Settings() {
    return g_running ? g_host.settings : nullptr;
}

bool Running() { return g_running; }

bool Active() { return g_running && Enabled() && !Account().second.empty(); }

void SignIn(const std::string& user, const std::string& password) {
    if (!g_running || user.empty() || password.empty()) {
        return;
    }
    {
        std::scoped_lock lock{g_client_mutex};
        if (g_logging_in) {
            return;
        }
        g_logging_in = true;
        rc_client_begin_login_with_password(g_client, user.c_str(), password.c_str(), OnPassword, nullptr);
    }
    MakeView();
}

void SignOut() {
    if (!g_running) {
        return;
    }
    {
        std::scoped_lock lock{g_client_mutex};
        SetHardcore(false);
        DropSet();
        rc_client_logout(g_client);
        g_logging_in = false;
    }
    Forget();
    Say(Words::kSignedOut);
}

std::shared_ptr<const View> GetView() {
    g_view_asked = true;
    std::scoped_lock lock{g_view_mutex};
    return g_view;
}

bool HasUnlockSound() {
    std::error_code ec;
    return !g_host.unlock_sound.empty() && std::filesystem::exists(g_host.unlock_sound, ec);
}

void SetNotice(std::function<void(const Notice&)> show) {
    std::scoped_lock lock{g_notice_mutex};
    g_notice = std::move(show);
}

void GameStarted(Game game) {
    if (!g_running) {
        return;
    }
    std::scoped_lock lock{g_client_mutex};
    DropSet();
    g_has_game = true;
    g_game = std::move(game);
    g_memory_ready = false;
    g_last_frame = Clock::now();
    g_hash_asked = g_hash_known = !g_game.hash.empty() || g_game.path.empty();
    if (g_game.goes_on) {
        SetHardcore(g_was_hardcore && HardcoreWanted());
    } else if (g_game.from_start) {
        SetHardcore(HardcoreWanted());
    }
    LoadIfReady();
}

void GameStopped() {
    if (!g_running) {
        return;
    }
    {
        std::scoped_lock lock{g_client_mutex};
        if (!g_has_game) {
            return;
        }
        g_was_hardcore = g_hardcore;
        SetHardcore(false);
        DropSet();
        g_has_game = false;
        g_hash_asked = g_hash_known = false;
        g_game = {};
    }
    MakeView();
}

void Frame() {
    if (!g_running) {
        return;
    }
    std::scoped_lock lock{g_client_mutex};
    if (!g_has_game) {
        return;
    }
    g_last_frame = Clock::now();
    if (!g_memory_ready) {
        g_memory_ready = true;
        LoadIfReady();
    }
    rc_client_do_frame(g_client);
}

bool GameReset(bool booting) {
    if (!g_running) {
        return false;
    }
    std::scoped_lock lock{g_client_mutex};
    if (!g_has_game && !booting) {
        return false;
    }
    // A game with no set stays without the rules.
    const bool wanted = HardcoreWanted() &&
                        (booting || g_loading || rc_client_has_achievements(g_client) || rc_client_has_leaderboards(g_client));
    const bool changed = wanted != g_hardcore;
    SetHardcore(wanted);
    rc_client_reset(g_client);
    if (changed && !booting) {
        Say(wanted ? Words::kHardcoreOn : Words::kHardcoreOff);
    }
    return changed;
}

bool HardcoreActive() { return g_hardcore; }

bool HardcoreWanted() {
    return Active() && Setting(Keys::kAchievementsHardcore, false);
}

void DisableHardcore() {
    std::scoped_lock lock{g_client_mutex};
    SetHardcore(false);
}

std::vector<uint8_t> SaveProgress() {
    std::scoped_lock lock{g_client_mutex};
    std::vector<uint8_t> out;
    if (!g_client || !rc_client_is_game_loaded(g_client)) {
        return out;
    }
    out.resize(rc_client_progress_size(g_client));
    if (out.empty() || rc_client_serialize_progress_sized(g_client, out.data(), out.size()) != RC_OK) {
        out.clear();
    }
    return out;
}

void LoadProgress(std::span<const uint8_t> progress) {
    std::scoped_lock lock{g_client_mutex};
    if (!g_client || !g_has_game) {
        return;
    }
    if (!rc_client_is_game_loaded(g_client)) {
        if (Enabled() && !Account().second.empty() && (g_loading || !g_load_asked)) {
            g_waiting_progress.emplace(progress.begin(), progress.end());
        }
        return;
    }
    const int result = progress.empty()
                           ? RC_NO_GAME_LOADED
                           : rc_client_deserialize_progress_sized(g_client, progress.data(), progress.size());
    if (result != RC_OK) {
        rc_client_reset(g_client);
    }
    VR_LOG_INFO("achievements: progress %s", result == RC_OK ? "of the state" : "started again (the state has none)");
}

// The core's bytes, the progress, how long that is (little-endian), kMagic.
void AppendProgress(std::vector<uint8_t>* state) {
    const std::vector<uint8_t> progress = SaveProgress();
    if (progress.empty()) {
        return;
    }
    state->insert(state->end(), progress.begin(), progress.end());
    for (int i = 0; i < 4; i++) {
        state->push_back(static_cast<uint8_t>(progress.size() >> (8 * i)));
    }
    state->insert(state->end(), std::begin(kMagic), std::end(kMagic));
}

std::vector<uint8_t> TakeProgress(std::vector<uint8_t>* state) {
    constexpr std::size_t kTail = sizeof(kMagic) + 4;
    const std::size_t size = state->size();
    if (size < kTail || std::memcmp(state->data() + size - sizeof(kMagic), kMagic, sizeof(kMagic)) != 0) {
        return {};
    }
    std::size_t length = 0;
    for (std::size_t i = 0; i < 4; i++) {
        length |= static_cast<std::size_t>((*state)[size - kTail + i]) << (8 * i);
    }
    if (length > size - kTail) {
        return {};
    }
    const auto from = state->end() - static_cast<std::ptrdiff_t>(kTail + length);
    std::vector<uint8_t> out(from, state->end() - static_cast<std::ptrdiff_t>(kTail));
    state->erase(from, state->end());
    return out;
}

} // namespace PSXR::VR::Achievements
