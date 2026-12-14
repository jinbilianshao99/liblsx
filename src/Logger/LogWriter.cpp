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
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace LSX_LIB {
namespace Logger {

void ConsoleWriter::Write(const std::string& text) {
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
    std::FILE* out = std::fopen(tmp.c_str(), "wbx");
    if (!out) return false;
    if (writeAndClose(out, lines, 0) &&
        MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
#else
    // Use a short sibling even when the target already consumes NAME_MAX bytes.
    // A distinct initial character also keeps the temporary name separate if the target vanished.
    const auto name = path.find_last_of('/') + 1;
    auto tmp = path.substr(0, name) + (path[name] == '.' ? "_lsx.XXXXXX" : ".lsx.XXXXXX");
    const int fd = ::mkstemp(tmp.data());
    if (fd < 0) return false;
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
            std::FILE* fresh = std::fopen(path.c_str(), "wbx");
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
                        : regularOrAbsent(path) && writeAndClose(std::fopen(path.c_str(), "ab"), lines, first);
        return loaded;
    }

    const std::string path;
    const std::size_t capacity;
    std::mutex mutex;
    Lines lines;
    bool loaded = false;
    std::size_t errors = 0;
};

FileWriter::FileWriter(const std::string& filepath, int max_lines) {
    const auto path = absolutePath(filepath);
    if (path.empty()) return;
    auto key = path;
#ifdef _WIN32
    CharLowerBuffA(key.data(), static_cast<DWORD>(key.size()));
#endif
    const auto limit = static_cast<std::size_t>(max_lines > 0 ? max_lines : 1);
    {
        static std::mutex mutex;
        static std::map<std::string, std::weak_ptr<State>> registry;
        std::lock_guard<std::mutex> guard(mutex);
        for (auto it = registry.begin(); it != registry.end(); ) {
            if (it->second.expired()) it = registry.erase(it);
            else ++it;
        }
        auto& slot = registry[key];
        auto active = slot.lock();
        if (active && active->capacity != limit) return;
        state_ = active ? std::move(active) : std::make_shared<State>(path, limit);
        slot = state_;
    }
    std::lock_guard<std::mutex> guard(state_->mutex);
    if (!state_->load()) ++state_->errors;
}

FileWriter::~FileWriter() = default;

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

} // namespace Logger
} // namespace LSX_LIB
