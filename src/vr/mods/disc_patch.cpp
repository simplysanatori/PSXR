// SPDX-FileCopyrightText: 2026 PSXR contributors
// SPDX-License-Identifier: GPL-3.0-or-later
// PSXR mods: disc_patch.h, the appliers. Every format makes a plan first (the new bytes of each
// changed range, the file's size and CRC32 before and after) from the patch and the untouched
// image, with all of the format's checks; only then Commit keeps the original bytes in the restore
// file, writes, and checks the whole file's CRC32 against the plan. A cancel or a failed write or
// check puts the original bytes back from memory before returning.
//
// TKPB v2 is read from the layout in gothamor's docs/native-app.md "Bundle format v2" (no code of
// his repo is used); the Mode 2 Form 1 EDC and ECC are ECMA-130's. IPS, BPS, PPF 1-3 and VCDIFF
// (RFC 3284, with xdelta3's Adler-32 window checksum) are from their public descriptions.

#include "vr/mods/disc_patch.h"

#include "vr/platform.h"

#include <zlib.h>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <string_view>
#include <system_error>

namespace PSXR::VR::Mods::DiscPatch {

namespace {

using Status = Result::Status;
using Bytes = std::vector<uint8_t>;

// The rows' notes (the menu's words; drafts until the owner approves them).
constexpr const char* kOtherVersion = "This Patch Is for Another Version of the Game";
constexpr const char* kNeedsBinCue = "Needs the BIN/CUE";
constexpr const char* kDamaged = "The Patch File Is Damaged";
constexpr const char* kCompressedPatch = "Compressed xdelta Patch Not Supported";
constexpr const char* kUnsupportedPatch = "Patch Format Not Supported";
constexpr const char* kNoImage = "Disc Image Not Found";
constexpr const char* kWriteFailed = "Could Not Write to the Disc Image";
constexpr const char* kRestoreDamaged = "The Restore File Is Damaged";
constexpr const char* kImageChanged = "The Disc Image Changed After Patching";
constexpr const char* kAlreadyApplied = "Already Applied";
constexpr const char* kCancelled = "Cancelled";
constexpr const char* kTooLarge = "Patch Too Large to Undo";

constexpr uint64_t kMaxPatch = 1ull << 30;  // a patch or restore file read into memory
uint64_t g_restore_limit = kMaxPatch;        // the largest restore file Apply writes (Remove reads it)
constexpr uint64_t kMaxWindow = 256ull << 20; // a VCDIFF window's source or target
constexpr size_t kPiece = 4u << 20;          // whole-file reads
constexpr size_t kBlock = 4096;              // the granularity of IPS, PPF, BPS and VCDIFF changes

Result Make(Status s, std::string e = {}) { return {s, std::move(e)}; }

std::string LowerExt(const std::string& path) {
    const auto slash = path.find_last_of(Platform::kSlashes);
    const auto dot = path.rfind('.');
    std::string ext = dot == std::string::npos || (slash != std::string::npos && dot < slash)
                          ? std::string{}
                          : path.substr(dot + 1);
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext;
}

std::string BaseName(const std::string& path) {
    const auto slash = path.find_last_of(Platform::kSlashes);
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string DirName(const std::string& path) {
    const auto slash = path.find_last_of(Platform::kSlashes);
    return slash == std::string::npos ? std::string(".") : path.substr(0, slash);
}

uint32_t Crc(uint32_t crc, const uint8_t* p, size_t n) {
    while (n > 0) {
        const uInt take = static_cast<uInt>(std::min<size_t>(n, 1u << 30));
        crc = static_cast<uint32_t>(crc32(crc, p, take));
        p += take;
        n -= take;
    }
    return crc;
}

uint16_t Le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t Le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
uint64_t Le64(const uint8_t* p) { return Le32(p) | (static_cast<uint64_t>(Le32(p + 4)) << 32); }

void Put16(Bytes& b, uint16_t v) {
    b.push_back(static_cast<uint8_t>(v));
    b.push_back(static_cast<uint8_t>(v >> 8));
}
void Put32(Bytes& b, uint32_t v) {
    for (int i = 0; i < 4; i++) {
        b.push_back(static_cast<uint8_t>(v >> (8 * i)));
    }
}
void Put64(Bytes& b, uint64_t v) {
    Put32(b, static_cast<uint32_t>(v));
    Put32(b, static_cast<uint32_t>(v >> 32));
}

//////////////////////////////////////////////////////////////////////////
// Files
//////////////////////////////////////////////////////////////////////////

#ifdef _WIN32
// PSXR: the same calls by Win32 (reads and writes at an offset; the names are UTF-8, as the program's code page).
class File {
public:
    File() = default;
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    ~File() {
        if (IsOpen()) {
            CloseHandle(file_);
        }
    }
    bool Open(const std::string& path, bool write) {
        return Create(path, write ? GENERIC_READ | GENERIC_WRITE : GENERIC_READ, OPEN_EXISTING);
    }
    bool CreateNew(const std::string& path) { return Create(path, GENERIC_WRITE, CREATE_ALWAYS); }
    bool IsOpen() const { return file_ != INVALID_HANDLE_VALUE; }
    uint64_t Size() const {
        LARGE_INTEGER size{};
        return GetFileSizeEx(file_, &size) ? static_cast<uint64_t>(size.QuadPart) : 0;
    }
    /// Up to `n` bytes at `off` (fewer at the end of the file); -1 on an error.
    int64_t ReadSome(uint64_t off, void* dst, size_t n) const {
        size_t done = 0;
        while (done < n) {
            OVERLAPPED at = At(off + done);
            DWORD got = 0;
            if (!ReadFile(file_, static_cast<uint8_t*>(dst) + done, Piece(n - done), &got, &at)) {
                if (GetLastError() != ERROR_HANDLE_EOF) {
                    return -1;
                }
                break;
            }
            if (got == 0) {
                break;
            }
            done += got;
        }
        return static_cast<int64_t>(done);
    }
    bool Read(uint64_t off, void* dst, size_t n) const {
        return ReadSome(off, dst, n) == static_cast<int64_t>(n);
    }
    bool Write(uint64_t off, const void* src, size_t n) {
        size_t done = 0;
        while (done < n) {
            OVERLAPPED at = At(off + done);
            DWORD put = 0;
            if (!WriteFile(file_, static_cast<const uint8_t*>(src) + done, Piece(n - done), &put, &at) || put == 0) {
                return false;
            }
            done += put;
        }
        return true;
    }
    bool Truncate(uint64_t size) {
        LARGE_INTEGER to{};
        to.QuadPart = static_cast<LONGLONG>(size);
        return SetFilePointerEx(file_, to, nullptr, FILE_BEGIN) && SetEndOfFile(file_);
    }
    bool Sync() { return FlushFileBuffers(file_) != 0; }

private:
    bool Create(const std::string& path, DWORD access, DWORD how) {
        file_ = CreateFileW(std::filesystem::path(path).c_str(), access, FILE_SHARE_READ, nullptr, how,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
        return IsOpen();
    }
    static OVERLAPPED At(uint64_t off) {
        OVERLAPPED at{};
        at.Offset = static_cast<DWORD>(off);
        at.OffsetHigh = static_cast<DWORD>(off >> 32);
        return at;
    }
    static DWORD Piece(size_t n) { return static_cast<DWORD>(std::min<size_t>(n, 1u << 30)); }

    HANDLE file_ = INVALID_HANDLE_VALUE;
};
#else
class File {
public:
    File() = default;
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    ~File() {
        if (fd_ >= 0) {
            ::close(fd_);
        }
    }
    bool Open(const std::string& path, bool write) {
        fd_ = ::open(path.c_str(), (write ? O_RDWR : O_RDONLY) | O_CLOEXEC);
        return fd_ >= 0;
    }
    bool IsOpen() const { return fd_ >= 0; }
    uint64_t Size() const {
        struct stat st {};
        return fstat(fd_, &st) == 0 ? static_cast<uint64_t>(st.st_size) : 0;
    }
    /// Up to `n` bytes at `off` (fewer at the end of the file); -1 on an error.
    int64_t ReadSome(uint64_t off, void* dst, size_t n) const {
        size_t done = 0;
        while (done < n) {
            const ssize_t r = ::pread(fd_, static_cast<uint8_t*>(dst) + done, n - done,
                                      static_cast<off_t>(off + done));
            if (r < 0 && errno == EINTR) {
                continue;
            }
            if (r < 0) {
                return -1;
            }
            if (r == 0) {
                break;
            }
            done += static_cast<size_t>(r);
        }
        return static_cast<int64_t>(done);
    }
    bool Read(uint64_t off, void* dst, size_t n) const {
        return ReadSome(off, dst, n) == static_cast<int64_t>(n);
    }
    bool Write(uint64_t off, const void* src, size_t n) {
        size_t done = 0;
        while (done < n) {
            const ssize_t w = ::pwrite(fd_, static_cast<const uint8_t*>(src) + done, n - done,
                                       static_cast<off_t>(off + done));
            if (w < 0 && errno == EINTR) {
                continue;
            }
            if (w <= 0) {
                return false;
            }
            done += static_cast<size_t>(w);
        }
        return true;
    }
    bool Truncate(uint64_t size) { return ::ftruncate(fd_, static_cast<off_t>(size)) == 0; }
    bool Sync() { return ::fsync(fd_) == 0; }

private:
    int fd_ = -1;
};
#endif

bool Exists(const std::string& path) {
    std::error_code ec;
    return std::filesystem::exists(path, ec);
}

void Unlink(const std::string& path) {
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

std::optional<Bytes> ReadAll(const std::string& path, uint64_t max) {
    File f;
    if (!f.Open(path, false)) {
        return std::nullopt;
    }
    const uint64_t size = f.Size();
    if (size > max) {
        return std::nullopt;
    }
    Bytes b(static_cast<size_t>(size));
    if (size && !f.Read(0, b.data(), b.size())) {
        return std::nullopt;
    }
    return b;
}

/// `data` to `path` through a temporary file, synced, then renamed over it.
bool WriteAtomically(const std::string& path, const Bytes& data) {
    const std::string tmp = path + ".tmp";
#ifdef _WIN32
    bool ok = false;
    {
        File f;
        ok = f.CreateNew(tmp) && f.Write(0, data.data(), data.size()) && f.Sync();
    }
    std::error_code ec;
    if (ok) {
        std::filesystem::rename(tmp, path, ec);
    }
    if (!ok || ec) {
        Unlink(tmp);
        return false;
    }
    return true;
#else
    const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) {
        return false;
    }
    size_t done = 0;
    bool ok = true;
    while (done < data.size()) {
        const ssize_t w = ::write(fd, data.data() + done, data.size() - done);
        if (w < 0 && errno == EINTR) {
            continue;
        }
        if (w <= 0) {
            ok = false;
            break;
        }
        done += static_cast<size_t>(w);
    }
    ok = ok && ::fsync(fd) == 0;
    ok = (::close(fd) == 0) && ok;
    if (!ok || ::rename(tmp.c_str(), path.c_str()) != 0) {
        Unlink(tmp);
        return false;
    }
    const int dir = ::open(DirName(path).c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dir >= 0) {
        ::fsync(dir);
        ::close(dir);
    }
    return true;
#endif
}

//////////////////////////////////////////////////////////////////////////
// The image's files
//////////////////////////////////////////////////////////////////////////

/// A .cue's FILE entries in order, the one holding the first data (MODE) track first.
std::vector<std::string> CueFiles(const std::string& cue) {
    const std::optional<Bytes> text = ReadAll(cue, 1u << 20);
    if (!text) {
        return {};
    }
    std::vector<std::string> files;
    int data_file = -1;
    std::string line;
    const std::string dir = DirName(cue);
    auto handle = [&](std::string l) {
        while (!l.empty() && (l.back() == '\r' || l.back() == ' ' || l.back() == '\t')) {
            l.pop_back();
        }
        const size_t start = l.find_first_not_of(" \t");
        if (start == std::string::npos) {
            return;
        }
        l = l.substr(start);
        std::string upper = l;
        std::transform(upper.begin(), upper.end(), upper.begin(),
                       [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        if (upper.rfind("FILE ", 0) == 0) {
            std::string rest = l.substr(5);
            std::string name;
            if (!rest.empty() && rest[0] == '"') {
                const size_t end = rest.find('"', 1);
                if (end == std::string::npos) {
                    return;
                }
                name = rest.substr(1, end - 1);
            } else {
                const size_t sp = rest.rfind(' ');
                name = sp == std::string::npos ? rest : rest.substr(0, sp);
            }
            files.push_back(std::filesystem::path(name).is_absolute() ? name : dir + "/" + name);
        } else if (upper.rfind("TRACK ", 0) == 0 && upper.find("MODE") != std::string::npos &&
                   data_file < 0 && !files.empty()) {
            data_file = static_cast<int>(files.size()) - 1;
        }
    };
    for (uint8_t c : *text) {
        if (c == '\n') {
            handle(line);
            line.clear();
        } else {
            line.push_back(static_cast<char>(c));
        }
    }
    handle(line);
    if (data_file > 0) {
        std::rotate(files.begin(), files.begin() + data_file, files.begin() + data_file + 1);
    }
    return files;
}

std::vector<std::string> ImageFiles(const Image& image) {
    if (!image.files.empty()) {
        return image.files;
    }
    const std::string ext = LowerExt(image.game);
    if (ext == "cue") {
        return CueFiles(image.game);
    }
    if (ext == "bin" || ext == "iso" || ext == "img") {
        return {image.game};
    }
    return {};
}

//////////////////////////////////////////////////////////////////////////
// Progress and cancel
//////////////////////////////////////////////////////////////////////////

struct Job {
    const Progress* progress = nullptr;
    const std::atomic_bool* cancel = nullptr;
    int last = -1;

    bool Cancelled() const { return cancel && cancel->load(); }
    void Report(int percent) {
        percent = std::clamp(percent, 0, 100);
        if (percent != last && progress && *progress) {
            last = percent;
            (*progress)(percent);
        }
    }
    void Part(int lo, int hi, uint64_t done, uint64_t total) {
        Report(lo + static_cast<int>(total ? (static_cast<double>(hi - lo) * done / total) : 0));
    }
};

//////////////////////////////////////////////////////////////////////////
// Plans
//////////////////////////////////////////////////////////////////////////

struct Change {
    uint64_t offset = 0;
    Bytes bytes;
};

/// One file's change: the new bytes, sorted by offset and not overlapping.
struct FilePlan {
    std::string path;
    uint64_t old_size = 0, new_size = 0;
    uint32_t old_crc = 0, new_crc = 0;
    std::vector<Change> changes;
};

enum class Pass { Ok, Cancelled, Error };

/// CRC32 of `f`'s first `size` bytes (zeros past its end), with `changes` over them.
Pass FileCrc(const File& f, uint64_t size, const std::vector<Change>* changes, Job& job, int lo,
             int hi, uint32_t* out) {
    const uint64_t file_size = f.Size();
    Bytes buf(kPiece);
    uint32_t crc = 0;
    size_t next = 0;
    for (uint64_t pos = 0; pos < size;) {
        if (job.Cancelled()) {
            return Pass::Cancelled;
        }
        const size_t n = static_cast<size_t>(std::min<uint64_t>(kPiece, size - pos));
        size_t have = 0;
        if (pos < file_size) {
            const int64_t r = f.ReadSome(pos, buf.data(), n);
            if (r < 0) {
                return Pass::Error;
            }
            have = static_cast<size_t>(r);
        }
        std::fill(buf.begin() + static_cast<std::ptrdiff_t>(have),
                  buf.begin() + static_cast<std::ptrdiff_t>(n), 0);
        if (changes) {
            while (next < changes->size() &&
                   (*changes)[next].offset + (*changes)[next].bytes.size() <= pos) {
                next++;
            }
            for (size_t i = next; i < changes->size() && (*changes)[i].offset < pos + n; i++) {
                const Change& c = (*changes)[i];
                const uint64_t from = std::max(c.offset, pos);
                const uint64_t to = std::min<uint64_t>(c.offset + c.bytes.size(), pos + n);
                std::memcpy(buf.data() + (from - pos), c.bytes.data() + (from - c.offset),
                            static_cast<size_t>(to - from));
            }
        }
        crc = Crc(crc, buf.data(), n);
        pos += n;
        job.Part(lo, hi, pos, size);
    }
    *out = crc;
    return Pass::Ok;
}

Result FromPass(Pass p) {
    return p == Pass::Cancelled ? Make(Status::Cancelled, kCancelled) : Make(Status::Failed, kWriteFailed);
}

//////////////////////////////////////////////////////////////////////////
// The restore file
//////////////////////////////////////////////////////////////////////////
//
// "PSXRDPR1", u32 version 1, u32 format, u32 file count; each file: u16 name length, its name (no
// folder), u64 size before, u64 size after, u32 CRC32 before, u32 CRC32 after, u32 range count,
// each range: u64 offset, u32 length, the bytes as they were. Then the CRC32 of all of it.

constexpr char kRestoreMagic[8] = {'P', 'S', 'X', 'R', 'D', 'P', 'R', '1'};

struct RestoreFile {
    std::string name;
    uint64_t old_size = 0, new_size = 0;
    uint32_t old_crc = 0, new_crc = 0;
    std::vector<Change> ranges; // the original bytes
};

struct Restore {
    Format format = Format::Unknown;
    std::vector<RestoreFile> files;
};

Bytes EncodeRestore(const Restore& r) {
    Bytes b(kRestoreMagic, kRestoreMagic + 8);
    Put32(b, 1);
    Put32(b, static_cast<uint32_t>(r.format));
    Put32(b, static_cast<uint32_t>(r.files.size()));
    for (const RestoreFile& f : r.files) {
        Put16(b, static_cast<uint16_t>(f.name.size()));
        b.insert(b.end(), f.name.begin(), f.name.end());
        Put64(b, f.old_size);
        Put64(b, f.new_size);
        Put32(b, f.old_crc);
        Put32(b, f.new_crc);
        Put32(b, static_cast<uint32_t>(f.ranges.size()));
        for (const Change& c : f.ranges) {
            Put64(b, c.offset);
            Put32(b, static_cast<uint32_t>(c.bytes.size()));
            b.insert(b.end(), c.bytes.begin(), c.bytes.end());
        }
    }
    Put32(b, Crc(0, b.data(), b.size()));
    return b;
}

std::optional<Restore> DecodeRestore(const Bytes& b) {
    if (b.size() < 24 || std::memcmp(b.data(), kRestoreMagic, 8) != 0 ||
        Le32(b.data() + b.size() - 4) != Crc(0, b.data(), b.size() - 4) || Le32(b.data() + 8) != 1) {
        return std::nullopt;
    }
    const size_t end = b.size() - 4;
    size_t at = 12;
    auto need = [&](size_t n) { return at + n <= end; };
    Restore r;
    r.format = static_cast<Format>(Le32(b.data() + at));
    at += 4;
    const uint32_t count = Le32(b.data() + at);
    at += 4;
    for (uint32_t i = 0; i < count; i++) {
        RestoreFile f;
        if (!need(2)) {
            return std::nullopt;
        }
        const uint16_t len = Le16(b.data() + at);
        at += 2;
        if (!need(len + 32u)) {
            return std::nullopt;
        }
        f.name.assign(reinterpret_cast<const char*>(b.data() + at), len);
        at += len;
        f.old_size = Le64(b.data() + at);
        f.new_size = Le64(b.data() + at + 8);
        f.old_crc = Le32(b.data() + at + 16);
        f.new_crc = Le32(b.data() + at + 20);
        const uint32_t ranges = Le32(b.data() + at + 24);
        at += 28;
        for (uint32_t k = 0; k < ranges; k++) {
            if (!need(12)) {
                return std::nullopt;
            }
            Change c;
            c.offset = Le64(b.data() + at);
            const uint32_t n = Le32(b.data() + at + 8);
            at += 12;
            if (!need(n)) {
                return std::nullopt;
            }
            c.bytes.assign(b.begin() + static_cast<std::ptrdiff_t>(at), b.begin() + static_cast<std::ptrdiff_t>(at + n));
            at += n;
            f.ranges.push_back(std::move(c));
        }
        r.files.push_back(std::move(f));
    }
    if (at != end) {
        return std::nullopt;
    }
    return r;
}

//////////////////////////////////////////////////////////////////////////
// Commit: restore file, write, check; or back to how it was
//////////////////////////////////////////////////////////////////////////

struct OpenPlan {
    FilePlan* plan = nullptr;
    File file;
    std::vector<Change> before; // the bytes the changes replace (within the size before), and the cut tail
};

/// Puts every file back as it was before Commit wrote; true when each reads back its CRC32 before.
bool Rollback(std::vector<OpenPlan>& open) {
    bool ok = true;
    Job none;
    for (OpenPlan& o : open) {
        for (const Change& c : o.before) {
            ok &= o.file.Write(c.offset, c.bytes.data(), c.bytes.size());
        }
        ok &= o.file.Truncate(o.plan->old_size);
        ok &= o.file.Sync();
        uint32_t crc = 0;
        ok &= FileCrc(o.file, o.plan->old_size, nullptr, none, 0, 0, &crc) == Pass::Ok && crc == o.plan->old_crc;
    }
    return ok;
}

/// Writes the plans (all checks passed). With a `restore` path, the original bytes go there first.
/// Progress from `lo` (writing) and `mid` (the check after) to `hi`.
Result Commit(std::vector<FilePlan>& plans, Format format, const std::string& restore, Job& job, int lo,
              int mid, int hi = 100) {
    std::vector<OpenPlan> open(plans.size());
    Restore r;
    r.format = format;
    if (!restore.empty()) {
        // What the restore file will hold; past what Remove reads, there would be no way back.
        uint64_t need = 24;
        for (const FilePlan& p : plans) {
            need += 34 + BaseName(p.path).size();
            for (const Change& c : p.changes) {
                if (c.offset < p.old_size) {
                    need += 12 + std::min<uint64_t>(c.bytes.size(), p.old_size - c.offset);
                }
            }
            if (p.new_size < p.old_size) {
                need += 12 + (p.old_size - p.new_size);
            }
        }
        if (need > g_restore_limit) {
            return Make(Status::Unsupported, kTooLarge);
        }
    }
    uint64_t total = 0;
    for (size_t i = 0; i < plans.size(); i++) {
        OpenPlan& o = open[i];
        o.plan = &plans[i];
        if (!o.file.Open(o.plan->path, true) || o.file.Size() != o.plan->old_size) {
            return Make(Status::Failed, kWriteFailed);
        }
        RestoreFile rf;
        rf.name = BaseName(o.plan->path);
        rf.old_size = o.plan->old_size;
        rf.new_size = o.plan->new_size;
        rf.old_crc = o.plan->old_crc;
        rf.new_crc = o.plan->new_crc;
        for (const Change& c : o.plan->changes) {
            total += c.bytes.size();
            if (c.offset >= o.plan->old_size) {
                continue;
            }
            Change b;
            b.offset = c.offset;
            b.bytes.resize(static_cast<size_t>(std::min<uint64_t>(c.bytes.size(), o.plan->old_size - c.offset)));
            if (!o.file.Read(b.offset, b.bytes.data(), b.bytes.size())) {
                return Make(Status::Failed, kWriteFailed);
            }
            o.before.push_back(b);
        }
        if (o.plan->new_size < o.plan->old_size) {
            Change tail;
            tail.offset = o.plan->new_size;
            tail.bytes.resize(static_cast<size_t>(o.plan->old_size - o.plan->new_size));
            if (!o.file.Read(tail.offset, tail.bytes.data(), tail.bytes.size())) {
                return Make(Status::Failed, kWriteFailed);
            }
            o.before.push_back(tail);
        }
        rf.ranges = o.before;
        r.files.push_back(std::move(rf));
    }
    if (job.Cancelled()) {
        return Make(Status::Cancelled, kCancelled);
    }
    if (!restore.empty() && !WriteAtomically(restore, EncodeRestore(r))) {
        return Make(Status::Failed, kWriteFailed);
    }
    auto undo = [&](Status s, const char* why) {
        const bool back = Rollback(open);
        if (back && !restore.empty()) {
            Unlink(restore);
        }
        // Not back: the restore file stays for Remove.
        return Make(back ? s : Status::Failed, back ? why : kWriteFailed);
    };

    uint64_t written = 0;
    for (OpenPlan& o : open) {
        for (const Change& c : o.plan->changes) {
            for (size_t at = 0; at < c.bytes.size();) {
                if (job.Cancelled()) {
                    return undo(Status::Cancelled, kCancelled);
                }
                const size_t n = std::min<size_t>(c.bytes.size() - at, 1u << 20);
                if (!o.file.Write(c.offset + at, c.bytes.data() + at, n)) {
                    return undo(Status::Failed, kWriteFailed);
                }
                at += n;
                written += n;
                job.Part(lo, mid, written, total);
            }
        }
        if ((o.file.Size() != o.plan->new_size && !o.file.Truncate(o.plan->new_size)) || !o.file.Sync()) {
            return undo(Status::Failed, kWriteFailed);
        }
    }
    for (size_t i = 0; i < open.size(); i++) {
        OpenPlan& o = open[i];
        const int a = mid + (hi - mid) * static_cast<int>(i) / static_cast<int>(open.size());
        const int b = mid + (hi - mid) * static_cast<int>(i + 1) / static_cast<int>(open.size());
        uint32_t crc = 0;
        const Pass p = FileCrc(o.file, o.plan->new_size, nullptr, job, a, b, &crc);
        if (p == Pass::Cancelled) {
            return undo(Status::Cancelled, kCancelled);
        }
        if (p != Pass::Ok || crc != o.plan->new_crc || o.file.Size() != o.plan->new_size) {
            return undo(Status::Failed, kWriteFailed);
        }
    }
    job.Report(hi);
    return Make(Status::Ok);
}

//////////////////////////////////////////////////////////////////////////
// Building a changed file from the untouched one
//////////////////////////////////////////////////////////////////////////

/// Bytes over the source file in 4 KiB blocks, for patches that write at offsets (IPS, PPF).
class Overlay {
public:
    Overlay(const File& src, uint64_t src_size) : src_(src), src_size_(src_size) {}
    bool Write(uint64_t off, const uint8_t* p, size_t n) {
        while (n > 0) {
            Bytes* b = Block(off / kBlock);
            if (!b) {
                return false;
            }
            const size_t in = static_cast<size_t>(off % kBlock);
            const size_t take = std::min(n, kBlock - in);
            std::memcpy(b->data() + in, p, take);
            off += take;
            p += take;
            n -= take;
        }
        return true;
    }
    bool Fill(uint64_t off, uint8_t v, uint64_t n) {
        const Bytes run(static_cast<size_t>(std::min<uint64_t>(n, kBlock)), v);
        while (n > 0) {
            const size_t take = static_cast<size_t>(std::min<uint64_t>(n, run.size()));
            if (!Write(off, run.data(), take)) {
                return false;
            }
            off += take;
            n -= take;
        }
        return true;
    }
    /// The blocks that differ from the source, cut at `new_size`, merged where they touch.
    bool Changes(uint64_t new_size, std::vector<Change>* out) const {
        Bytes orig(kBlock);
        for (const auto& [index, bytes] : blocks_) {
            const uint64_t start = index * kBlock;
            if (start >= new_size) {
                break;
            }
            const size_t len = static_cast<size_t>(std::min<uint64_t>(kBlock, new_size - start));
            const size_t have = start < src_size_ ? static_cast<size_t>(std::min<uint64_t>(len, src_size_ - start)) : 0;
            bool differs = have < len; // grows past the source's end
            if (!differs) {
                if (!src_.Read(start, orig.data(), have)) {
                    return false;
                }
                differs = std::memcmp(orig.data(), bytes.data(), len) != 0;
            }
            if (!differs) {
                continue;
            }
            if (!out->empty() && out->back().offset + out->back().bytes.size() == start) {
                out->back().bytes.insert(out->back().bytes.end(), bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(len));
            } else {
                out->push_back({start, Bytes(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(len))});
            }
        }
        return true;
    }

private:
    Bytes* Block(uint64_t index) {
        auto it = blocks_.find(index);
        if (it != blocks_.end()) {
            return &it->second;
        }
        Bytes b(kBlock, 0);
        const uint64_t start = index * kBlock;
        if (start < src_size_) {
            const size_t have = static_cast<size_t>(std::min<uint64_t>(kBlock, src_size_ - start));
            if (!src_.Read(start, b.data(), have)) {
                return nullptr;
            }
        }
        return &blocks_.emplace(index, std::move(b)).first->second;
    }
    const File& src_;
    uint64_t src_size_;
    std::map<uint64_t, Bytes> blocks_;
};

/// A target written front to back from the source and itself (BPS, VCDIFF): only the 4 KiB blocks
/// that differ from the source are kept; the target's CRC32 is counted on the way.
class Target {
public:
    Target(const File& src, uint64_t src_size) : src_(src), src_size_(src_size) { cur_.reserve(kBlock); }
    uint64_t Pos() const { return pos_; }
    uint32_t Crc32() const { return crc_; }
    bool Failed() const { return failed_; }

    void Put(const uint8_t* p, size_t n) {
        crc_ = Crc(crc_, p, n);
        while (n > 0) {
            const size_t take = std::min(n, kBlock - cur_.size());
            cur_.insert(cur_.end(), p, p + take);
            p += take;
            n -= take;
            pos_ += take;
            if (cur_.size() == kBlock) {
                Flush();
            }
        }
    }
    /// The source's bytes [off, off + n).
    bool PutSource(uint64_t off, uint64_t n) {
        if (off > src_size_ || n > src_size_ - off) {
            return false;
        }
        Bytes buf(static_cast<size_t>(std::min<uint64_t>(n, 1u << 16)));
        while (n > 0) {
            const size_t take = static_cast<size_t>(std::min<uint64_t>(n, buf.size()));
            if (!src_.Read(off, buf.data(), take)) {
                failed_ = true;
                return false;
            }
            Put(buf.data(), take);
            off += take;
            n -= take;
        }
        return true;
    }
    /// The target's own earlier bytes from `off`; may run into what it writes (a repeat), so each
    /// piece only reads bytes already there.
    bool PutTarget(uint64_t off, uint64_t n) {
        if (off >= pos_) {
            return false;
        }
        Bytes buf;
        while (n > 0) {
            const size_t take = static_cast<size_t>(std::min<uint64_t>({n, pos_ - off, 1u << 16}));
            buf.resize(take);
            for (size_t i = 0; i < take; i++) {
                buf[i] = At(off + i);
            }
            Put(buf.data(), take);
            off += take;
            n -= take;
        }
        return !failed_;
    }
    /// The target's earlier bytes [off, off + n) into `out` (VCD_TARGET windows).
    bool Copy(uint64_t off, uint64_t n, Bytes* out) {
        if (off > pos_ || n > pos_ - off) {
            return false;
        }
        out->resize(static_cast<size_t>(n));
        for (uint64_t i = 0; i < n; i++) {
            (*out)[static_cast<size_t>(i)] = At(off + i);
        }
        return !failed_;
    }
    void Finish(std::vector<Change>* out) {
        if (!cur_.empty()) {
            Flush();
        }
        for (const auto& [index, bytes] : changed_) {
            const uint64_t start = index * kBlock;
            if (!out->empty() && out->back().offset + out->back().bytes.size() == start) {
                out->back().bytes.insert(out->back().bytes.end(), bytes.begin(), bytes.end());
            } else {
                out->push_back({start, bytes});
            }
        }
    }

private:
    void Flush() {
        const uint64_t start = pos_ - cur_.size();
        bool differs = start + cur_.size() > src_size_;
        if (!differs) {
            Bytes orig(cur_.size());
            if (!src_.Read(start, orig.data(), orig.size())) {
                failed_ = true;
            }
            differs = orig != cur_;
        }
        if (differs) {
            changed_[start / kBlock] = cur_;
        }
        cur_.clear();
    }
    uint8_t At(uint64_t p) {
        const uint64_t cur_start = pos_ - cur_.size();
        if (p >= cur_start) {
            return cur_[static_cast<size_t>(p - cur_start)];
        }
        const uint64_t index = p / kBlock;
        if (auto it = changed_.find(index); it != changed_.end()) {
            return it->second[static_cast<size_t>(p % kBlock)];
        }
        if (cache_index_ != index) {
            cache_.assign(kBlock, 0);
            const uint64_t start = index * kBlock;
            const size_t have = start < src_size_ ? static_cast<size_t>(std::min<uint64_t>(kBlock, src_size_ - start)) : 0;
            if (have && !src_.Read(start, cache_.data(), have)) {
                failed_ = true;
            }
            cache_index_ = index;
        }
        return cache_[static_cast<size_t>(p % kBlock)];
    }

    const File& src_;
    uint64_t src_size_;
    std::map<uint64_t, Bytes> changed_;
    Bytes cur_;
    uint64_t pos_ = 0;
    uint32_t crc_ = 0;
    uint64_t cache_index_ = UINT64_MAX;
    Bytes cache_;
    bool failed_ = false;
};

//////////////////////////////////////////////////////////////////////////
// ECMA-130 Mode 2 Form 1: EDC and ECC
//////////////////////////////////////////////////////////////////////////

struct EccTables {
    std::array<uint8_t, 256> f{}, b{};
    std::array<uint32_t, 256> edc{};
    EccTables() {
        for (uint32_t i = 0; i < 256; i++) {
            const uint32_t j = (i << 1) ^ ((i & 0x80) ? 0x11D : 0);
            f[i] = static_cast<uint8_t>(j);
            b[i ^ j] = static_cast<uint8_t>(i);
            uint32_t e = i;
            for (int k = 0; k < 8; k++) {
                e = (e >> 1) ^ ((e & 1) ? 0xD8018001u : 0);
            }
            edc[i] = e;
        }
    }
};
const EccTables& Tables() {
    static const EccTables t;
    return t;
}

// The P (86 x 24) or Q (52 x 43) parity of the 2340 bytes from the sector's header.
void EccBlock(const uint8_t* src, uint32_t major_count, uint32_t minor_count, uint32_t major_mult,
              uint32_t minor_inc, uint8_t* dest) {
    const EccTables& t = Tables();
    const uint32_t size = major_count * minor_count;
    for (uint32_t major = 0; major < major_count; major++) {
        uint32_t index = (major >> 1) * major_mult + (major & 1);
        uint8_t a = 0, b = 0;
        for (uint32_t minor = 0; minor < minor_count; minor++) {
            const uint8_t v = src[index];
            index += minor_inc;
            if (index >= size) {
                index -= size;
            }
            a ^= v;
            b ^= v;
            a = t.f[a];
        }
        a = t.b[t.f[a] ^ b];
        dest[major] = a;
        dest[major + major_count] = a ^ b;
    }
}

/// EDC (subheader and user data) and ECC (with the header taken as zeros) of a Mode 2 Form 1 sector.
void FixForm1(uint8_t* s) {
    const EccTables& t = Tables();
    uint32_t edc = 0;
    for (size_t i = 16; i < 16 + 8 + 2048; i++) {
        edc = (edc >> 8) ^ t.edc[(edc ^ s[i]) & 0xFF];
    }
    for (int i = 0; i < 4; i++) {
        s[2072 + i] = static_cast<uint8_t>(edc >> (8 * i));
    }
    uint8_t header[4];
    std::memcpy(header, s + 12, 4);
    std::memset(s + 12, 0, 4);
    EccBlock(s + 12, 86, 24, 2, 86, s + 2076);
    EccBlock(s + 12, 52, 43, 86, 88, s + 2076 + 172);
    std::memcpy(s + 12, header, 4);
}

bool IsForm1(const uint8_t* s) {
    static const uint8_t sync[12] = {0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0};
    return std::memcmp(s, sync, 12) == 0 && s[15] == 2 && (s[18] & 0x20) == 0;
}

//////////////////////////////////////////////////////////////////////////
// TKPB v2
//////////////////////////////////////////////////////////////////////////

constexpr size_t kSector = 2352;
constexpr size_t kUser = 2048;

struct TkpbSector {
    uint32_t lba, source, original_crc, source_crc, patched_crc, first_run;
    uint16_t runs, flags;
    uint8_t subheader[4];
};

Result PlanTkpb(const Bytes& p, const std::string& track, Job& job, FilePlan* plan) {
    constexpr size_t kHeader = 68;
    if (p.size() < kHeader + 4 || std::memcmp(p.data(), "TKPB", 4) != 0) {
        return Make(Status::Damaged, kDamaged);
    }
    if (Le32(p.data() + p.size() - 4) != Crc(0, p.data(), p.size() - 4)) {
        return Make(Status::Damaged, kDamaged);
    }
    if (Le16(p.data() + 4) != 2) {
        return Make(Status::Unsupported, kUnsupportedPatch);
    }
    const uint16_t header_flags = Le16(p.data() + 6);
    const uint64_t track_size = Le64(p.data() + 8);
    const uint32_t original_crc = Le32(p.data() + 16);
    const uint32_t patched_crc = Le32(p.data() + 20);
    const uint32_t sector_count = Le32(p.data() + 56);
    const uint32_t run_count = Le32(p.data() + 60);
    const uint32_t data_size = Le32(p.data() + 64);
    const uint64_t expect = kHeader + 32ull * sector_count + 8ull * run_count + data_size + 4;
    if (header_flags != 0 || expect != p.size() || track_size == 0 || track_size % kSector != 0) {
        return Make(Status::Damaged, kDamaged);
    }
    const uint64_t track_sectors = track_size / kSector;
    const uint8_t* sec_table = p.data() + kHeader;
    const uint8_t* run_table = sec_table + 32ull * sector_count;
    const uint8_t* blob = run_table + 8ull * run_count;

    std::vector<TkpbSector> sectors(sector_count);
    for (uint32_t i = 0; i < sector_count; i++) {
        const uint8_t* e = sec_table + 32ull * i;
        TkpbSector& s = sectors[i];
        s = {Le32(e), Le32(e + 4), Le32(e + 8), Le32(e + 12), Le32(e + 16), Le32(e + 20), Le16(e + 24), Le16(e + 26), {}};
        std::memcpy(s.subheader, e + 28, 4);
        const bool copy = s.flags & 1;
        if ((s.flags & ~3u) || s.lba >= track_sectors || (i && s.lba <= sectors[i - 1].lba) ||
            uint64_t(s.first_run) + s.runs > run_count || (!copy && s.source != s.lba) ||
            (copy && s.source >= track_sectors)) {
            return Make(Status::Damaged, kDamaged);
        }
        for (uint32_t r = 0; r < s.runs; r++) {
            const uint8_t* run = run_table + 8ull * (s.first_run + r);
            if (uint32_t(Le16(run)) + Le16(run + 2) > kUser || uint64_t(Le32(run + 4)) + Le16(run + 2) > data_size) {
                return Make(Status::Damaged, kDamaged);
            }
        }
    }
    // A copy's source is never one of the patched sectors.
    std::vector<uint32_t> lbas(sector_count);
    for (uint32_t i = 0; i < sector_count; i++) {
        lbas[i] = sectors[i].lba;
    }
    for (const TkpbSector& s : sectors) {
        if ((s.flags & 1) && std::binary_search(lbas.begin(), lbas.end(), s.source)) {
            return Make(Status::Damaged, kDamaged);
        }
    }

    File f;
    if (!f.Open(track, false)) {
        return Make(Status::Failed, kNoImage);
    }
    if (f.Size() != track_size) {
        return Make(Status::OtherVersion, kOtherVersion);
    }
    uint32_t crc = 0;
    if (const Pass pass = FileCrc(f, track_size, nullptr, job, 0, 30, &crc); pass != Pass::Ok) {
        return FromPass(pass);
    }
    if (crc == patched_crc) {
        return Make(Status::AlreadyApplied, kAlreadyApplied);
    }
    if (crc != original_crc) {
        return Make(Status::OtherVersion, kOtherVersion);
    }

    plan->path = track;
    plan->old_size = plan->new_size = track_size;
    plan->old_crc = original_crc;
    plan->new_crc = patched_crc;
    Bytes raw(kSector), src(kSector);
    for (uint32_t i = 0; i < sector_count; i++) {
        if (job.Cancelled()) {
            return Make(Status::Cancelled, kCancelled);
        }
        const TkpbSector& s = sectors[i];
        if (!f.Read(uint64_t(s.lba) * kSector, raw.data(), kSector) ||
            !f.Read(uint64_t(s.source) * kSector, src.data(), kSector)) {
            return Make(Status::Failed, kWriteFailed);
        }
        // The track's CRC32 matched: a sector that isn't what the bundle says is the bundle's fault.
        if (!IsForm1(raw.data()) || !IsForm1(src.data()) || Crc(0, raw.data() + 24, kUser) != s.original_crc ||
            Crc(0, src.data() + 24, kUser) != s.source_crc) {
            return Make(Status::Damaged, kDamaged);
        }
        std::memcpy(raw.data() + 24, src.data() + 24, kUser); // the same sector unless a copy
        for (uint32_t r = 0; r < s.runs; r++) {
            const uint8_t* run = run_table + 8ull * (s.first_run + r);
            std::memcpy(raw.data() + 24 + Le16(run), blob + Le32(run + 4), Le16(run + 2));
        }
        if (s.flags & 2) {
            std::memcpy(raw.data() + 16, s.subheader, 4);
            std::memcpy(raw.data() + 20, s.subheader, 4);
        }
        if (Crc(0, raw.data() + 24, kUser) != s.patched_crc || !IsForm1(raw.data())) {
            return Make(Status::Damaged, kDamaged);
        }
        FixForm1(raw.data());
        plan->changes.push_back({uint64_t(s.lba) * kSector, raw});
        job.Part(30, 33, i + 1, sector_count);
    }
    // The track as it will be must be the patched one, before anything is written.
    if (const Pass pass = FileCrc(f, track_size, &plan->changes, job, 33, 60, &crc); pass != Pass::Ok) {
        return FromPass(pass);
    }
    if (crc != patched_crc) {
        return Make(Status::Damaged, kDamaged);
    }
    return Make(Status::Ok);
}

//////////////////////////////////////////////////////////////////////////
// IPS
//////////////////////////////////////////////////////////////////////////

Result PlanIps(const Bytes& p, const std::string& path, Job& job, FilePlan* plan) {
    if (p.size() < 8 || std::memcmp(p.data(), "PATCH", 5) != 0) {
        return Make(Status::Damaged, kDamaged);
    }
    struct Record {
        uint32_t offset;
        uint32_t size;
        bool rle;
        uint8_t value;
        size_t data;
    };
    std::vector<Record> records;
    size_t at = 5;
    bool eof = false;
    std::optional<uint32_t> truncate;
    while (at + 3 <= p.size()) {
        if (std::memcmp(p.data() + at, "EOF", 3) == 0) {
            at += 3;
            eof = true;
            break;
        }
        if (at + 5 > p.size()) {
            return Make(Status::Damaged, kDamaged);
        }
        Record r{};
        r.offset = (uint32_t(p[at]) << 16) | (uint32_t(p[at + 1]) << 8) | p[at + 2];
        r.size = (uint32_t(p[at + 3]) << 8) | p[at + 4];
        at += 5;
        if (r.size == 0) {
            if (at + 3 > p.size()) {
                return Make(Status::Damaged, kDamaged);
            }
            r.rle = true;
            r.size = (uint32_t(p[at]) << 8) | p[at + 1];
            r.value = p[at + 2];
            at += 3;
        } else {
            if (at + r.size > p.size()) {
                return Make(Status::Damaged, kDamaged);
            }
            r.data = at;
            at += r.size;
        }
        records.push_back(r);
    }
    if (!eof) {
        return Make(Status::Damaged, kDamaged);
    }
    if (p.size() - at == 3) { // the truncation extension: the file's new size
        truncate = (uint32_t(p[at]) << 16) | (uint32_t(p[at + 1]) << 8) | p[at + 2];
    } else if (p.size() != at) {
        return Make(Status::Damaged, kDamaged);
    }

    File f;
    if (!f.Open(path, false)) {
        return Make(Status::Failed, kNoImage);
    }
    const uint64_t size = f.Size();
    uint64_t new_size = size;
    Overlay o(f, size);
    for (const Record& r : records) {
        const bool ok = r.rle ? o.Fill(r.offset, r.value, r.size) : o.Write(r.offset, p.data() + r.data, r.size);
        if (!ok) {
            return Make(Status::Failed, kWriteFailed);
        }
        new_size = std::max<uint64_t>(new_size, uint64_t(r.offset) + r.size);
    }
    if (truncate) {
        new_size = *truncate;
    }
    plan->path = path;
    plan->old_size = size;
    plan->new_size = new_size;
    if (!o.Changes(new_size, &plan->changes)) {
        return Make(Status::Failed, kWriteFailed);
    }
    if (plan->changes.empty() && new_size == size) {
        return Make(Status::AlreadyApplied, kAlreadyApplied);
    }
    if (const Pass pass = FileCrc(f, size, nullptr, job, 0, 30, &plan->old_crc); pass != Pass::Ok) {
        return FromPass(pass);
    }
    if (const Pass pass = FileCrc(f, new_size, &plan->changes, job, 30, 60, &plan->new_crc); pass != Pass::Ok) {
        return FromPass(pass);
    }
    return Make(Status::Ok);
}

//////////////////////////////////////////////////////////////////////////
// PPF 1, 2, 3
//////////////////////////////////////////////////////////////////////////

Result PlanPpf(const Bytes& p, const std::string& path, Job& job, FilePlan* plan) {
    if (p.size() < 56 || std::memcmp(p.data(), "PPF", 3) != 0 || p[4] != '0') {
        return Make(Status::Damaged, kDamaged);
    }
    const int version = p[3] - '0';
    if (version < 1 || version > 3) {
        return Make(Status::Unsupported, kUnsupportedPatch);
    }
    if (p[5] != version - 1) { // the encoding byte: 0, 1, 2
        return Make(Status::Damaged, kDamaged);
    }
    File f;
    if (!f.Open(path, false)) {
        return Make(Status::Failed, kNoImage);
    }
    const uint64_t size = f.Size();
    size_t at = 56;
    bool undo = false;
    size_t diz_len_bytes = 0;
    std::optional<uint64_t> block_at;
    const uint8_t* block = nullptr;
    if (version == 2) {
        if (p.size() < 56 + 4 + 1024) {
            return Make(Status::Damaged, kDamaged);
        }
        if (Le32(p.data() + 56) != size) {
            return Make(Status::OtherVersion, kOtherVersion);
        }
        block_at = 0x9320;
        block = p.data() + 60;
        at = 60 + 1024;
        diz_len_bytes = 4;
    } else if (version == 3) {
        if (p.size() < 60) {
            return Make(Status::Damaged, kDamaged);
        }
        const uint8_t image_type = p[56], block_check = p[57];
        undo = p[58] != 0;
        if (image_type > 1 || block_check > 1 || p[58] > 1) {
            return Make(Status::Damaged, kDamaged);
        }
        at = 60;
        if (block_check) {
            if (p.size() < 60 + 1024) {
                return Make(Status::Damaged, kDamaged);
            }
            block_at = image_type == 0 ? 0x9320 : 0x80A0;
            block = p.data() + 60;
            at += 1024;
        }
        diz_len_bytes = 2;
    }
    if (block_at) {
        Bytes have(1024);
        if (*block_at + 1024 > size || !f.Read(*block_at, have.data(), 1024) ||
            std::memcmp(have.data(), block, 1024) != 0) {
            return Make(Status::OtherVersion, kOtherVersion);
        }
    }
    // A file_id.diz at the end ("@BEGIN_FILE_ID.DIZ" ... "@END_FILE_ID.DIZ" and its length).
    static constexpr std::string_view kBegin = "@BEGIN_FILE_ID.DIZ";
    static constexpr std::string_view kEnd = "@END_FILE_ID.DIZ";
    size_t records_end = p.size();
    if (diz_len_bytes && p.size() >= at + kEnd.size() + diz_len_bytes &&
        std::memcmp(p.data() + p.size() - diz_len_bytes - kEnd.size(), kEnd.data(), kEnd.size()) == 0) {
        const std::string_view all(reinterpret_cast<const char*>(p.data()), p.size());
        const size_t begin = all.rfind(kBegin);
        if (begin == std::string_view::npos || begin < at) {
            return Make(Status::Damaged, kDamaged);
        }
        records_end = begin;
    }
    const size_t off_bytes = version == 3 ? 8 : 4;
    Overlay o(f, size);
    Bytes have;
    while (at < records_end) {
        if (at + off_bytes + 1 > records_end) {
            return Make(Status::Damaged, kDamaged);
        }
        const uint64_t off = off_bytes == 8 ? Le64(p.data() + at) : Le32(p.data() + at);
        const uint8_t len = p[at + off_bytes];
        at += off_bytes + 1;
        if (at + len * (undo ? 2u : 1u) > records_end) {
            return Make(Status::Damaged, kDamaged);
        }
        const uint8_t* data = p.data() + at;
        at += len;
        if (off + len > size) {
            return Make(Status::OtherVersion, kOtherVersion);
        }
        if (undo) { // the bytes this record replaces: a third check of the version
            have.resize(len);
            if (!f.Read(off, have.data(), len)) {
                return Make(Status::Failed, kWriteFailed);
            }
            if (std::memcmp(have.data(), p.data() + at, len) != 0 && std::memcmp(have.data(), data, len) != 0) {
                return Make(Status::OtherVersion, kOtherVersion);
            }
            at += len;
        }
        if (!o.Write(off, data, len)) {
            return Make(Status::Failed, kWriteFailed);
        }
    }
    plan->path = path;
    plan->old_size = plan->new_size = size;
    if (!o.Changes(size, &plan->changes)) {
        return Make(Status::Failed, kWriteFailed);
    }
    if (plan->changes.empty()) {
        return Make(Status::AlreadyApplied, kAlreadyApplied);
    }
    if (const Pass pass = FileCrc(f, size, nullptr, job, 0, 30, &plan->old_crc); pass != Pass::Ok) {
        return FromPass(pass);
    }
    if (const Pass pass = FileCrc(f, size, &plan->changes, job, 30, 60, &plan->new_crc); pass != Pass::Ok) {
        return FromPass(pass);
    }
    return Make(Status::Ok);
}

//////////////////////////////////////////////////////////////////////////
// BPS
//////////////////////////////////////////////////////////////////////////

bool BpsNumber(const Bytes& p, size_t& at, size_t end, uint64_t* out) {
    uint64_t data = 0, shift = 1;
    for (int i = 0; i < 10; i++) {
        if (at >= end) {
            return false;
        }
        const uint8_t x = p[at++];
        data += (x & 0x7F) * shift;
        if (x & 0x80) {
            *out = data;
            return true;
        }
        shift <<= 7;
        data += shift;
    }
    return false;
}

Result PlanBps(const Bytes& p, const std::string& path, Job& job, FilePlan* plan) {
    if (p.size() < 4 + 3 + 12 || std::memcmp(p.data(), "BPS1", 4) != 0) {
        return Make(Status::Damaged, kDamaged);
    }
    const size_t end = p.size() - 12;
    const uint32_t source_crc = Le32(p.data() + end);
    const uint32_t target_crc = Le32(p.data() + end + 4);
    if (Le32(p.data() + end + 8) != Crc(0, p.data(), p.size() - 4)) {
        return Make(Status::Damaged, kDamaged);
    }
    size_t at = 4;
    uint64_t source_size = 0, target_size = 0, meta = 0;
    if (!BpsNumber(p, at, end, &source_size) || !BpsNumber(p, at, end, &target_size) ||
        !BpsNumber(p, at, end, &meta) || meta > end - at) {
        return Make(Status::Damaged, kDamaged);
    }
    at += static_cast<size_t>(meta);

    File f;
    if (!f.Open(path, false)) {
        return Make(Status::Failed, kNoImage);
    }
    const uint64_t size = f.Size();
    uint32_t crc = 0;
    if (const Pass pass = FileCrc(f, size, nullptr, job, 0, 30, &crc); pass != Pass::Ok) {
        return FromPass(pass);
    }
    if (size == target_size && crc == target_crc && (size != source_size || crc != source_crc)) {
        return Make(Status::AlreadyApplied, kAlreadyApplied);
    }
    if (size != source_size || crc != source_crc) {
        return Make(Status::OtherVersion, kOtherVersion);
    }

    Target t(f, size);
    uint64_t source_rel = 0, target_rel = 0;
    while (at < end) {
        if (job.Cancelled()) {
            return Make(Status::Cancelled, kCancelled);
        }
        uint64_t d = 0;
        if (!BpsNumber(p, at, end, &d)) {
            return Make(Status::Damaged, kDamaged);
        }
        const uint64_t len = (d >> 2) + 1;
        if (len > target_size - std::min(target_size, t.Pos())) {
            return Make(Status::Damaged, kDamaged);
        }
        bool ok = true;
        switch (d & 3) {
        case 0: // SourceRead: the source's bytes at the same place
            ok = t.PutSource(t.Pos(), len);
            break;
        case 1: // TargetRead: the patch's own bytes
            ok = len <= end - at;
            if (ok) {
                t.Put(p.data() + at, static_cast<size_t>(len));
                at += static_cast<size_t>(len);
            }
            break;
        default: { // SourceCopy, TargetCopy: from a relative offset
            uint64_t o = 0;
            ok = BpsNumber(p, at, end, &o);
            const uint64_t delta = o >> 1;
            uint64_t& rel = (d & 3) == 2 ? source_rel : target_rel;
            if (ok && (o & 1)) {
                ok = delta <= rel;
                rel -= ok ? delta : 0;
            } else if (ok) {
                rel += delta;
            }
            if (ok) {
                ok = (d & 3) == 2 ? t.PutSource(rel, len) : t.PutTarget(rel, len);
                rel += len;
            }
            break;
        }
        }
        if (!ok) {
            return Make(t.Failed() ? Status::Failed : Status::Damaged, t.Failed() ? kWriteFailed : kDamaged);
        }
        job.Part(30, 60, t.Pos(), target_size);
    }
    if (t.Pos() != target_size || t.Crc32() != target_crc || t.Failed()) {
        return Make(Status::Damaged, kDamaged);
    }
    plan->path = path;
    plan->old_size = size;
    plan->new_size = target_size;
    plan->old_crc = crc;
    plan->new_crc = target_crc;
    t.Finish(&plan->changes);
    return Make(Status::Ok);
}

//////////////////////////////////////////////////////////////////////////
// VCDIFF (xdelta3), no secondary compression
//////////////////////////////////////////////////////////////////////////

bool VcdNumber(const uint8_t* p, size_t& at, size_t end, uint64_t* out) {
    uint64_t v = 0;
    for (int i = 0; i < 10; i++) {
        if (at >= end) {
            return false;
        }
        const uint8_t b = p[at++];
        if (v > (UINT64_MAX >> 7)) {
            return false;
        }
        v = (v << 7) | (b & 0x7F);
        if (!(b & 0x80)) {
            *out = v;
            return true;
        }
    }
    return false;
}

enum VcdInst : uint8_t { kNoop = 0, kAdd = 1, kRun = 2, kCopy = 3 };
struct VcdCode {
    uint8_t type1, size1, mode1, type2, size2, mode2;
};

/// RFC 3284 5.6: the default code table.
const std::array<VcdCode, 256>& VcdTable() {
    static const std::array<VcdCode, 256> table = [] {
        std::array<VcdCode, 256> t{};
        size_t i = 0;
        t[i++] = {kRun, 0, 0, kNoop, 0, 0};
        for (uint8_t s = 0; s <= 17; s++) {
            t[i++] = {kAdd, s, 0, kNoop, 0, 0};
        }
        for (uint8_t m = 0; m <= 8; m++) {
            t[i++] = {kCopy, 0, m, kNoop, 0, 0};
            for (uint8_t s = 4; s <= 18; s++) {
                t[i++] = {kCopy, s, m, kNoop, 0, 0};
            }
        }
        for (uint8_t m = 0; m <= 5; m++) {
            for (uint8_t a = 1; a <= 4; a++) {
                for (uint8_t s = 4; s <= 6; s++) {
                    t[i++] = {kAdd, a, 0, kCopy, s, m};
                }
            }
        }
        for (uint8_t m = 6; m <= 8; m++) {
            for (uint8_t a = 1; a <= 4; a++) {
                t[i++] = {kAdd, a, 0, kCopy, 4, m};
            }
        }
        for (uint8_t m = 0; m <= 8; m++) {
            t[i++] = {kCopy, 4, m, kAdd, 1, 0};
        }
        return t;
    }();
    return table;
}

Result PlanXdelta(const Bytes& p, const std::string& path, Job& job, FilePlan* plan) {
    if (p.size() < 5 || p[0] != 0xD6 || p[1] != 0xC3 || p[2] != 0xC4) {
        return Make(Status::Damaged, kDamaged);
    }
    if (p[3] != 0) {
        return Make(Status::Unsupported, kUnsupportedPatch);
    }
    const uint8_t hdr = p[4];
    size_t at = 5;
    const size_t end = p.size();
    if (hdr & ~0x07u) {
        return Make(Status::Damaged, kDamaged);
    }
    if (hdr & 0x01) { // the secondary compressor's id; only a window that uses it is refused
        if (at >= end) {
            return Make(Status::Damaged, kDamaged);
        }
        at++;
    }
    if (hdr & 0x02) { // an application-defined code table
        return Make(Status::Unsupported, kCompressedPatch);
    }
    if (hdr & 0x04) { // xdelta3's application header (file names)
        uint64_t n = 0;
        if (!VcdNumber(p.data(), at, end, &n) || n > end - at) {
            return Make(Status::Damaged, kDamaged);
        }
        at += static_cast<size_t>(n);
    }

    File f;
    if (!f.Open(path, false)) {
        return Make(Status::Failed, kNoImage);
    }
    const uint64_t size = f.Size();
    Target t(f, size);
    const auto& table = VcdTable();
    Bytes segment, out;
    size_t windows = 0;
    while (at < end) {
        if (job.Cancelled()) {
            return Make(Status::Cancelled, kCancelled);
        }
        const uint8_t win = p[at++];
        if (win & ~0x07u || (win & 0x03) == 0x03) {
            return Make(Status::Damaged, kDamaged);
        }
        uint64_t seg_len = 0, seg_pos = 0;
        if (win & 0x03) {
            if (!VcdNumber(p.data(), at, end, &seg_len) || !VcdNumber(p.data(), at, end, &seg_pos) ||
                seg_len > kMaxWindow) {
                return Make(Status::Damaged, kDamaged);
            }
            if (win & 0x01) {
                if (seg_pos > size || seg_len > size - seg_pos) {
                    return Make(Status::OtherVersion, kOtherVersion);
                }
                segment.resize(static_cast<size_t>(seg_len));
                if (seg_len && !f.Read(seg_pos, segment.data(), segment.size())) {
                    return Make(Status::Failed, kWriteFailed);
                }
            } else if (!t.Copy(seg_pos, seg_len, &segment)) {
                return Make(Status::Damaged, kDamaged);
            }
        } else {
            segment.clear();
        }
        uint64_t delta_len = 0, target_len = 0, data_len = 0, inst_len = 0, addr_len = 0;
        if (!VcdNumber(p.data(), at, end, &delta_len) || delta_len > end - at) {
            return Make(Status::Damaged, kDamaged);
        }
        const size_t delta_end = at + static_cast<size_t>(delta_len);
        if (!VcdNumber(p.data(), at, delta_end, &target_len) || target_len > kMaxWindow || at >= delta_end) {
            return Make(Status::Damaged, kDamaged);
        }
        const uint8_t delta_ind = p[at++];
        if (!VcdNumber(p.data(), at, delta_end, &data_len) || !VcdNumber(p.data(), at, delta_end, &inst_len) ||
            !VcdNumber(p.data(), at, delta_end, &addr_len)) {
            return Make(Status::Damaged, kDamaged);
        }
        if (delta_ind != 0) {
            return Make(Status::Unsupported, kCompressedPatch);
        }
        std::optional<uint32_t> adler;
        if (win & 0x04) {
            if (at + 4 > delta_end) {
                return Make(Status::Damaged, kDamaged);
            }
            adler = (uint32_t(p[at]) << 24) | (uint32_t(p[at + 1]) << 16) | (uint32_t(p[at + 2]) << 8) | p[at + 3];
            at += 4;
        }
        if (data_len + inst_len + addr_len != delta_end - at) {
            return Make(Status::Damaged, kDamaged);
        }
        const uint8_t* data = p.data() + at;
        const uint8_t* inst = data + data_len;
        const uint8_t* addr = inst + inst_len;
        size_t dpos = 0, ipos = 0, apos = 0;
        uint64_t near[4] = {};
        uint64_t same[3 * 256] = {};
        size_t next_near = 0;
        out.clear();
        out.reserve(static_cast<size_t>(target_len));
        auto one = [&](uint8_t type, uint8_t code_size, uint8_t mode) -> bool {
            if (type == kNoop) {
                return true;
            }
            uint64_t n = code_size;
            if (n == 0 && !VcdNumber(inst, ipos, static_cast<size_t>(inst_len), &n)) {
                return false;
            }
            if (n > target_len - out.size()) {
                return false;
            }
            if (type == kAdd) {
                if (n > data_len - dpos) {
                    return false;
                }
                out.insert(out.end(), data + dpos, data + dpos + n);
                dpos += static_cast<size_t>(n);
                return true;
            }
            if (type == kRun) {
                if (dpos >= data_len) {
                    return false;
                }
                out.insert(out.end(), static_cast<size_t>(n), data[dpos++]);
                return true;
            }
            // COPY: the address, from the caches (s_near 4, s_same 3).
            const uint64_t here = seg_len + out.size();
            uint64_t a = 0;
            if (mode == 0) {
                if (!VcdNumber(addr, apos, static_cast<size_t>(addr_len), &a)) {
                    return false;
                }
            } else if (mode == 1) {
                uint64_t back = 0;
                if (!VcdNumber(addr, apos, static_cast<size_t>(addr_len), &back) || back > here) {
                    return false;
                }
                a = here - back;
            } else if (mode < 6) {
                uint64_t plus = 0;
                if (!VcdNumber(addr, apos, static_cast<size_t>(addr_len), &plus)) {
                    return false;
                }
                a = near[mode - 2] + plus;
            } else {
                if (apos >= addr_len) {
                    return false;
                }
                a = same[(mode - 6) * 256 + addr[apos++]];
            }
            near[next_near] = a;
            next_near = (next_near + 1) % 4;
            same[a % (3 * 256)] = a;
            if (a >= here) {
                return false;
            }
            for (uint64_t k = 0; k < n; k++) {
                const uint64_t q = a + k;
                if (q < seg_len) {
                    out.push_back(segment[static_cast<size_t>(q)]);
                } else if (q - seg_len < out.size()) {
                    out.push_back(out[static_cast<size_t>(q - seg_len)]);
                } else {
                    return false;
                }
            }
            return true;
        };
        while (ipos < inst_len) {
            const VcdCode& c = table[inst[ipos++]];
            if (!one(c.type1, c.size1, c.mode1) || !one(c.type2, c.size2, c.mode2)) {
                return Make(Status::Damaged, kDamaged);
            }
        }
        if (out.size() != target_len || dpos != data_len || apos != addr_len) {
            return Make(Status::Damaged, kDamaged);
        }
        if (adler && static_cast<uint32_t>(adler32(1, out.data(), static_cast<uInt>(out.size()))) != *adler) {
            // A window made from another source doesn't add up.
            return Make(windows == 0 && (win & 0x01) ? Status::OtherVersion : Status::Damaged,
                        windows == 0 && (win & 0x01) ? kOtherVersion : kDamaged);
        }
        t.Put(out.data(), out.size());
        if (t.Failed()) {
            return Make(Status::Failed, kWriteFailed);
        }
        at = delta_end;
        windows++;
        job.Part(0, 50, at, end);
    }
    if (windows == 0) {
        return Make(Status::Damaged, kDamaged);
    }
    plan->path = path;
    plan->old_size = size;
    plan->new_size = t.Pos();
    plan->new_crc = t.Crc32();
    t.Finish(&plan->changes);
    if (plan->changes.empty() && plan->new_size == size) {
        return Make(Status::AlreadyApplied, kAlreadyApplied);
    }
    if (const Pass pass = FileCrc(f, size, nullptr, job, 50, 60, &plan->old_crc); pass != Pass::Ok) {
        return FromPass(pass);
    }
    return Make(Status::Ok);
}

struct Back {
    size_t before = 0, after = 0, partial = 0;
};

/// Plans that put the image back as the restore file says it was. A file as it was is left out;
/// one as Apply left it goes back, and so does one an Apply cut off part-way left (the restore
/// file's bytes over it give the CRC32 before). Anything else: OtherVersion, nothing planned.
Result PlanBack(const Restore& r, const std::vector<std::string>& files, Job& job, int lo, int hi,
                std::vector<FilePlan>* plans, Back* back) {
    for (size_t i = 0; i < r.files.size(); i++) {
        const RestoreFile& rf = r.files[i];
        const auto it = std::find_if(files.begin(), files.end(), [&](const std::string& p) { return BaseName(p) == rf.name; });
        File f;
        if (it == files.end() || !f.Open(*it, false)) {
            return Make(Status::Failed, kNoImage);
        }
        const int n = static_cast<int>(r.files.size());
        const int a = lo + (hi - lo) * static_cast<int>(i) / n;
        const int mid = lo + (hi - lo) * (2 * static_cast<int>(i) + 1) / (2 * n);
        const int b = lo + (hi - lo) * static_cast<int>(i + 1) / n;
        const uint64_t size = f.Size();
        uint32_t crc = 0;
        if (const Pass pass = FileCrc(f, size, nullptr, job, a, mid, &crc); pass != Pass::Ok) {
            return FromPass(pass);
        }
        if (size == rf.old_size && crc == rf.old_crc) {
            back->before++;
            continue;
        }
        if (size == rf.new_size && crc == rf.new_crc) {
            back->after++;
        } else {
            uint32_t fixed = 0;
            if (const Pass pass = FileCrc(f, rf.old_size, &rf.ranges, job, mid, b, &fixed); pass != Pass::Ok) {
                return FromPass(pass);
            }
            if (fixed != rf.old_crc) {
                return Make(Status::OtherVersion, kImageChanged);
            }
            back->partial++;
        }
        FilePlan plan;
        plan.path = *it;
        plan.old_size = size;
        plan.new_size = rf.old_size;
        plan.old_crc = crc;
        plan.new_crc = rf.old_crc;
        plan.changes = rf.ranges;
        plans->push_back(std::move(plan));
    }
    return Make(Status::Ok);
}

std::optional<Restore> ReadRestore(const std::string& path) {
    const std::optional<Bytes> data = ReadAll(path, kMaxPatch);
    return data ? DecodeRestore(*data) : std::nullopt;
}

/// A restore file left by an earlier Apply: the image as it says after (AlreadyApplied), as it says
/// before (an old restore file: Apply goes on), cut off part-way (put back first, then Apply goes
/// on), or something else (OtherVersion).
std::optional<Result> CheckOldRestore(const std::string& restore, const std::vector<std::string>& files, Job& job) {
    if (restore.empty() || !Exists(restore)) {
        return std::nullopt;
    }
    const std::optional<Restore> r = ReadRestore(restore);
    if (!r) {
        return Make(Status::Failed, kRestoreDamaged);
    }
    std::vector<FilePlan> plans;
    Back back;
    if (const Result res = PlanBack(*r, files, job, 0, 0, &plans, &back); res.status != Status::Ok) {
        return res;
    }
    if (back.after > 0) {
        return back.after == r->files.size() ? Make(Status::AlreadyApplied, kAlreadyApplied)
                                             : Make(Status::OtherVersion, kImageChanged);
    }
    if (!plans.empty()) {
        // Before the Apply's own progress: this stays at 0%.
        if (const Result w = Commit(plans, r->format, std::string(), job, 0, 0, 0); w.status != Status::Ok) {
            return w;
        }
    }
    return std::nullopt;
}

} // namespace

void SetRestoreLimitForTests(uint64_t bytes) {
    g_restore_limit = bytes ? bytes : kMaxPatch;
}

void FixForm1Sector(uint8_t* sector) {
    FixForm1(sector);
}

Format Detect(const std::string& patch_path) {
    unsigned char h[8] = {};
    std::ifstream in(patch_path, std::ios::binary);
    in.read(reinterpret_cast<char*>(h), sizeof(h));
    const auto n = in.gcount();
    if (n >= 4 && h[0] == 'T' && h[1] == 'K' && h[2] == 'P' && h[3] == 'B') {
        return Format::Tkpb;
    }
    if (n >= 5 && h[0] == 'P' && h[1] == 'A' && h[2] == 'T' && h[3] == 'C' && h[4] == 'H') {
        return Format::Ips;
    }
    if (n >= 4 && h[0] == 'B' && h[1] == 'P' && h[2] == 'S' && h[3] == '1') {
        return Format::Bps;
    }
    if (n >= 3 && h[0] == 'P' && h[1] == 'P' && h[2] == 'F') {
        return Format::Ppf;
    }
    if (n >= 3 && h[0] == 0xD6 && h[1] == 0xC3 && h[2] == 0xC4) {
        return Format::Xdelta;
    }
    return Format::Unknown;
}

Format FromName(const std::string& name) {
    if (name == "tkp") {
        return Format::Tkpb;
    }
    if (name == "ips") {
        return Format::Ips;
    }
    if (name == "bps") {
        return Format::Bps;
    }
    if (name == "ppf") {
        return Format::Ppf;
    }
    if (name == "xdelta") {
        return Format::Xdelta;
    }
    return Format::Unknown;
}

bool Patchable(const std::string& game_path) {
    const std::string ext = LowerExt(game_path);
    return ext == "cue" || ext == "bin" || ext == "iso" || ext == "img";
}

Result Apply(const Image& image, const std::string& patch, Format format, const std::string& restore,
             const Progress& progress, const std::atomic_bool* cancel) {
    Job job;
    job.progress = &progress;
    job.cancel = cancel;
    job.Report(0);
    if (!Patchable(image.game)) {
        return Make(Status::Unsupported, kNeedsBinCue);
    }
    for (const std::string& f : image.files) {
        if (!Patchable(f)) {
            return Make(Status::Unsupported, kNeedsBinCue);
        }
    }
    const std::vector<std::string> files = ImageFiles(image);
    if (files.empty() || !Exists(files[0])) {
        return Make(Status::Failed, kNoImage);
    }
    const Format detected = Detect(patch);
    if (format == Format::Unknown) {
        format = detected;
    }
    if (format == Format::Unknown || detected != format) {
        return Make(Status::Damaged, kDamaged);
    }
    if (std::optional<Result> old = CheckOldRestore(restore, files, job)) {
        return *old;
    }
    const std::optional<Bytes> p = ReadAll(patch, kMaxPatch);
    if (!p) {
        return Make(Status::Damaged, kDamaged);
    }
    std::vector<FilePlan> plans(1);
    Result r;
    switch (format) {
    case Format::Tkpb:
        r = PlanTkpb(*p, files[0], job, &plans[0]);
        break;
    case Format::Ips:
        r = PlanIps(*p, files[0], job, &plans[0]);
        break;
    case Format::Bps:
        r = PlanBps(*p, files[0], job, &plans[0]);
        break;
    case Format::Ppf:
        r = PlanPpf(*p, files[0], job, &plans[0]);
        break;
    case Format::Xdelta:
        r = PlanXdelta(*p, files[0], job, &plans[0]);
        break;
    default:
        return Make(Status::Unsupported, kUnsupportedPatch);
    }
    if (r.status != Status::Ok) {
        return r;
    }
    if (job.Cancelled()) {
        return Make(Status::Cancelled, kCancelled);
    }
    return Commit(plans, format, restore, job, 60, 65);
}

Result Remove(const Image& image, const std::string& restore, const Progress& progress,
              const std::atomic_bool* cancel) {
    Job job;
    job.progress = &progress;
    job.cancel = cancel;
    job.Report(0);
    const std::optional<Restore> r = ReadRestore(restore);
    if (!r) {
        return Make(Status::Failed, kRestoreDamaged);
    }
    std::vector<FilePlan> plans;
    Back back;
    if (const Result res = PlanBack(*r, ImageFiles(image), job, 0, 40, &plans, &back); res.status != Status::Ok) {
        return res;
    }
    if (!plans.empty()) {
        const Result w = Commit(plans, r->format, std::string(), job, 40, 50);
        if (w.status != Status::Ok) {
            return w;
        }
    }
    Unlink(restore);
    job.Report(100);
    return Make(Status::Ok);
}

} // namespace PSXR::VR::Mods::DiscPatch
