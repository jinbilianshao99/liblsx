#include "LogWriter.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <map>
#include <mutex>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <atomic>
#include <fcntl.h>
#include <io.h>
#include <share.h>
#include <sys/stat.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace LSX_LIB {
namespace Logger {

namespace {
std::mutex& consoleMutex() {
    static auto* m = new std::mutex();
    return *m;
}
} // namespace

void ConsoleWriter::Write(const std::string& text) {
    std::lock_guard<std::mutex> guard(consoleMutex());
    std::cout << text << std::endl;
}

namespace {
using Lines = std::deque<std::string>;

// Resolve the directory, not the last component: a snapshot must never replace a symlink.
std::string absolutePath(const std::string& input) {
    if (input.empty() || input.find('\0') != std::string::npos) return {};
#ifdef _WIN32
    std::unique_ptr<char, decltype(&std::free)> full(_fullpath(nullptr, input.c_str(), 0), &std::free);
    return full ? full.get() : std::string{};
#else
    const auto pos = input.find_last_of('/');
    const auto dir = pos == std::string::npos ? "." : input.substr(0, pos + 1);
    const auto name = input.substr(pos == std::string::npos ? 0 : pos + 1);
    if (name.empty() || name == "." || name == "..") return {};
    std::unique_ptr<char, decltype(&std::free)> full(::realpath(dir.c_str(), nullptr), &std::free);
    if (!full) return {};
    std::string path(full.get());
    if (path.back() != '/') path += '/';
    return path + name;
#endif
}

bool regularOrAbsent(const std::string& path) {
#ifdef _WIN32
    const DWORD attributes = GetFileAttributesA(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) return GetLastError() == ERROR_FILE_NOT_FOUND;
    return !(attributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY));
#else
    struct stat st{};
    if (::lstat(path.c_str(), &st) != 0) return errno == ENOENT;
    return S_ISREG(st.st_mode);
#endif
}

// No unchecked reopen after a rollover. Each file is closed before publishing the snapshot.
bool writeAndClose(std::FILE* out, const Lines& lines, std::size_t first) {
    if (!out) return false;
    bool ok = true;
    for (std::size_t i = first; i < lines.size(); ++i) {
        const auto& line = lines[i];
        if (std::fwrite(line.data(), 1, line.size(), out) != line.size() ||
            std::fputc('\n', out) == EOF) {
            ok = false;
            break;
        }
    }
    if (std::fflush(out) != 0) ok = false;
    if (std::fclose(out) != 0) ok = false;
    return ok;
}

std::FILE* openAppendSafe(const std::string& path) {
#ifdef _WIN32
    return std::fopen(path.c_str(), "ab");
#else
    int flags = O_WRONLY | O_CREAT | O_APPEND;
#ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
#endif
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    const int fd = ::open(path.c_str(), flags, 0644);
    if (fd < 0) return nullptr;
#ifndef O_CLOEXEC
    (void)::fcntl(fd, F_SETFD, FD_CLOEXEC);
#endif
    std::FILE* out = ::fdopen(fd, "ab");
    if (!out) ::close(fd);
    return out;
#endif
}

std::FILE* openTruncateSafe(const std::string& path) {
#ifdef _WIN32
    int fd = -1;
    if (_sopen_s(&fd, path.c_str(), _O_WRONLY | _O_CREAT | _O_TRUNC | _O_BINARY,
                 _SH_DENYNO, _S_IREAD | _S_IWRITE) != 0) return nullptr;
    std::FILE* out = ::_fdopen(fd, "wb");
    if (!out) ::_close(fd);
    return out;
#else
    int flags = O_WRONLY | O_CREAT | O_TRUNC;
#ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
#endif
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    const int fd = ::open(path.c_str(), flags, 0644);
    if (fd < 0) return nullptr;
#ifndef O_CLOEXEC
    (void)::fcntl(fd, F_SETFD, FD_CLOEXEC);
#endif
    std::FILE* out = ::fdopen(fd, "wb");
    if (!out) ::close(fd);
    return out;
#endif
}

bool replaceFile(const std::string& src, const std::string& dst, bool optional = false) {
    if (!regularOrAbsent(src) || !regularOrAbsent(dst)) return false;
#ifdef _WIN32
    // Use the same path encoding as fopen, _sopen_s and GetFileAttributesA.
    if (MoveFileExA(src.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    return optional && GetLastError() == ERROR_FILE_NOT_FOUND;
#else
    if (std::rename(src.c_str(), dst.c_str()) == 0) return true;
    return optional && errno == ENOENT;
#endif
}

std::FILE* openExclusive(const std::string& path) {
#ifdef _WIN32
    int fd = -1;
    if (_sopen_s(&fd, path.c_str(), _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY,
                 _SH_DENYNO, _S_IREAD | _S_IWRITE) != 0) return nullptr;
    std::FILE* out = ::_fdopen(fd, "wb");
    if (!out) ::_close(fd);
    return out;
#else
    return std::fopen(path.c_str(), "wbx");
#endif
}

bool publish(const std::string& path, const Lines& lines) {
    if (!regularOrAbsent(path)) return false;
#ifdef _WIN32
    static std::atomic<unsigned long> sequence{0};
    // Walk ANSI characters so a multibyte trail byte cannot be mistaken for a separator.
    const char* name = path.c_str();
    for (const char* p = name; *p; p = CharNextA(p)) {
        if (*p == '\\' || *p == '/') name = p + 1;
    }
    const auto tmp = std::string(path.c_str(), name) + (*name == '.' ? "_lsx." : ".lsx.") +
                     std::to_string(GetCurrentProcessId()) + "." + std::to_string(sequence.fetch_add(1));
    std::FILE* out = openExclusive(tmp);
    if (!out) return false;
    if (writeAndClose(out, lines, 0) &&
        MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
#else
    // Use a short sibling even when the target already consumes NAME_MAX bytes.
    // A distinct initial character also keeps the temporary name separate if the target vanished.
    struct stat existing{};
    const mode_t mode = ::lstat(path.c_str(), &existing) == 0 ? (existing.st_mode & 0777) : 0644;
    const auto name = path.find_last_of('/') + 1;
    auto tmp = path.substr(0, name) + (path[name] == '.' ? "_lsx.XXXXXX" : ".lsx.XXXXXX");
    const int fd = ::mkstemp(tmp.data());
    if (fd < 0) return false;
    (void)::fchmod(fd, mode);
    std::FILE* out = ::fdopen(fd, "wb");
    if (!out) ::close(fd);
    if (writeAndClose(out, lines, 0) && std::rename(tmp.c_str(), path.c_str()) == 0) return true;
#endif
    std::remove(tmp.c_str());
    return false;
}
} // namespace

struct FileWriter::State {
    explicit State(std::string file, std::size_t limit)
        : path(std::move(file)), capacity(limit) {}

    bool push(std::string line) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.emplace_back(std::move(line));
        if (lines.size() <= capacity) return false;
        lines.pop_front();
        return true;
    }

    bool load() {
        if (loaded) return true;
        lines.clear();
        if (!regularOrAbsent(path)) return false;
        std::ifstream input(path, std::ios::binary);
        if (!input) {
            // Exclusive creation: an existing but unreadable log must not be truncated.
            std::FILE* fresh = openExclusive(path);
            if (!fresh || std::fclose(fresh) != 0) return false;
        } else {
            bool rewrite = false;
            std::string line;
            while (std::getline(input, line)) {
                // A final line without LF needs a delimiter before the next append.
                if (push(std::move(line)) || input.eof()) rewrite = true;
            }
            if (input.bad() || !input.eof()) return false;
            input.close();
            if (rewrite && !publish(path, lines)) return false;
        }
        loaded = true;
        return true;
    }

    bool write(const std::string& text) {
        if (!load()) return false;
        // On failure (even partial append), reload the physical file before the next write.
        loaded = false;
        const auto first = lines.size();
        bool rotate = false;
        std::size_t pos = 0;
        do {
            const auto end = text.find('\n', pos);
            if (push(text.substr(pos, end - pos))) rotate = true;
            if (end == std::string::npos) break;
            pos = end + 1;
        } while (pos < text.size());
        // Batch all physical lines of one call into at most one safe replacement.
        loaded = rotate ? publish(path, lines)
                        : regularOrAbsent(path) && writeAndClose(openAppendSafe(path), lines, first);
        return loaded;
    }

    const std::string path;
    const std::size_t capacity;
    std::mutex mutex;
    Lines lines;
    bool loaded = false;
    std::size_t errors = 0;
};

FileWriter::FileWriter(const std::string& filepath, int max_lines)
    : FileWriter(filepath, max_lines, nullptr) {}

FileWriter::FileWriter(const std::string& filepath, int max_lines, const FileWriter* previous) {
    const auto path = absolutePath(filepath);
    if (path.empty()) return;
    auto key = path;
#ifdef _WIN32
    CharLowerBuffA(key.data(), static_cast<DWORD>(key.size()));
#endif
    const auto limit = static_cast<std::size_t>(max_lines > 0 ? max_lines : 1);
    {
        // Immortal heap singletons prevent SIOF / destruction-order crashes from static Loggers.
        static auto* mutex = new std::mutex();
        static auto* registry = new std::map<std::string, std::weak_ptr<State>>();
        std::lock_guard<std::mutex> guard(*mutex);
        for (auto it = registry->begin(); it != registry->end(); ) {
            if (it->second.expired()) it = registry->erase(it);
            else ++it;
        }
        auto& slot = (*registry)[key];
        auto active = slot.lock();
        if (active && active->capacity != limit) {
            // Only the current logger and this local reference may own the old state.
            // Keep the registry locked until the replacement has loaded successfully.
            if (!previous || previous->state_ != active || active.use_count() != 2) return;
            auto next = std::make_shared<State>(path, limit);
            if (!next->load()) return;
            state_ = std::move(next);
            slot = state_;
            return;
        }
        state_ = active ? std::move(active) : std::make_shared<State>(path, limit);
        slot = state_;
    }
    bool loaded;
    {
        std::lock_guard<std::mutex> guard(state_->mutex);
        loaded = state_->load();
        if (!loaded) ++state_->errors;
    }
    if (previous && !loaded) state_.reset();
}

FileWriter::~FileWriter() = default;

void FileWriter::RecordError() {
    if (!state_) return;
    std::lock_guard<std::mutex> guard(state_->mutex);
    ++state_->errors;
}

void FileWriter::RememberPath(std::string& configured) const {
    // State::path is immutable. Keep the original configuration if resolution failed.
    if (state_) configured = state_->path;
}

void FileWriter::Write(const std::string& text) {
    if (!state_) return;
    std::lock_guard<std::mutex> guard(state_->mutex);
    if (!state_->write(text)) ++state_->errors;
}

void FileWriter::Flush() {
    // Write already flushes and closes. Synchronize with any in-progress write.
    if (state_) {
        std::lock_guard<std::mutex> guard(state_->mutex);
    }
}

std::size_t FileWriter::ErrorCount() const {
    if (!state_) return 1; // Invalid path or incompatible limit on a shared destination.
    std::lock_guard<std::mutex> guard(state_->mutex);
    return state_->errors;
}

struct RotatingFileWriter::Impl {
    Impl(std::string path, std::size_t maxB, std::size_t maxF, std::size_t maxL)
        : filePath(std::move(path)), maxBytes(maxB), maxFiles(maxF), maxLines(maxL) {
        const auto abs = absolutePath(filePath);
        if (abs.empty()) {
            valid = false;
            errors = 1;
            return;
        }
        filePath = abs;
        valid = openCurrent(false);
        if (!valid) ++errors;
    }

    ~Impl() {
        closeCurrent();
    }

    bool closeCurrent() noexcept {
        if (!fp) return true;
        const bool flushed = std::fflush(fp) == 0;
        const bool closed = std::fclose(fp) == 0;
        fp = nullptr;
        return flushed && closed;
    }

    bool openCurrent(bool truncate) {
        if (!regularOrAbsent(filePath)) return false;
        fp = truncate ? openTruncateSafe(filePath) : openAppendSafe(filePath);
        if (!fp) return false;
        currentBytes = 0;
        currentLines = 0;
        if (!truncate) {
#ifdef _WIN32
            struct _stat64 st{};
            if (_stat64(filePath.c_str(), &st) == 0 && st.st_size > 0) {
                currentBytes = static_cast<std::size_t>(st.st_size);
            }
#else
            struct stat st{};
            if (::lstat(filePath.c_str(), &st) == 0 && st.st_size > 0) {
                currentBytes = static_cast<std::size_t>(st.st_size);
            }
#endif
            if (maxLines > 0 && currentBytes > 0) {
                std::ifstream in(filePath, std::ios::binary);
                std::string tmp;
                while (std::getline(in, tmp)) ++currentLines;
            }
        }
        return true;
    }

    bool rotate() {
        if (!closeCurrent()) return false;
        if (maxFiles == 0) {
            return openCurrent(true);
        }
        for (std::size_t i = maxFiles; i >= 2; --i) {
            const std::string src = filePath + "." + std::to_string(i - 1);
            const std::string dst = filePath + "." + std::to_string(i);
            if (!replaceFile(src, dst, true)) return false;
        }
        if (!replaceFile(filePath, filePath + ".1")) return false;
        return openCurrent(false);
    }

    void write(const std::string& text) {
        std::lock_guard<std::mutex> guard(mutex);
        if (!valid) {
            ++errors;
            return;
        }
        if (!fp && !openCurrent(false)) {
            ++errors;
            return;
        }
        const std::size_t incomingBytes = text.size() + 1;
        const bool byteLimitHit = maxBytes > 0 && currentBytes > 0 && (currentBytes + incomingBytes > maxBytes);
        const bool lineLimitHit = maxLines > 0 && currentLines >= maxLines;
        if (byteLimitHit || lineLimitHit) {
            if (!rotate()) {
                ++errors;
                return;
            }
        }
        if ((!text.empty() && std::fwrite(text.data(), 1, text.size(), fp) != text.size()) ||
            std::fputc('\n', fp) == EOF) {
            ++errors;
            return;
        }
        currentBytes += incomingBytes;
        ++currentLines;
    }

    void flush() {
        std::lock_guard<std::mutex> guard(mutex);
        if (fp && std::fflush(fp) != 0) {
            ++errors;
        }
    }

    std::size_t errorCount() const noexcept {
        std::lock_guard<std::mutex> guard(mutex);
        return errors;
    }

    std::string filePath;
    const std::size_t maxBytes;
    const std::size_t maxFiles;
    const std::size_t maxLines;
    std::FILE* fp = nullptr;
    std::size_t currentBytes = 0;
    std::size_t currentLines = 0;
    bool valid = true;
    std::size_t errors = 0;
    mutable std::mutex mutex;
};

RotatingFileWriter::RotatingFileWriter(const std::string& filePath,
                                       std::size_t maxBytes,
                                       std::size_t maxFiles,
                                       std::size_t maxLines)
    : impl_(std::make_unique<Impl>(filePath, maxBytes, maxFiles, maxLines)) {}

RotatingFileWriter::~RotatingFileWriter() = default;

void RotatingFileWriter::Write(const std::string& text) {
    if (impl_) impl_->write(text);
}

void RotatingFileWriter::Flush() {
    if (impl_) impl_->flush();
}

std::size_t RotatingFileWriter::ErrorCount() const noexcept {
    return impl_ ? impl_->errorCount() : 1;
}

} // namespace Logger
} // namespace LSX_LIB
