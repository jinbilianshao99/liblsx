/**
 * @file ConfigStore.cpp
 * @brief ConfigStore 实现
 */
#include "Config/ConfigStore.h"

#include <algorithm>
#include <condition_variable>
#include <exception>
#include <cctype>
#include <cstdlib>
#include <cstdio>
#include <cerrno>
#include <locale>
#include <locale.h>
#ifdef __APPLE__
#include <xlocale.h>
#endif
#include <iomanip>
#include <sstream>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace LSX_LIB {
namespace Config {

namespace
{
std::string lowerCopy(std::string s)
{
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// 只有需要保护的值才用带标记的引号，普通的路径与旧版引号仍按原始文本读取。
constexpr char quotedPrefix[] = "@lsx:\"";
std::string encodeValue(const std::string& value)
{
    const auto space = [](char c) { return std::isspace(static_cast<unsigned char>(c)); };
    if (value.empty()) return {};
    bool protect = value.rfind(quotedPrefix, 0) == 0 || space(value.front()) ||
                   space(value.back()) || value.find_first_of("\r\n") != std::string::npos;
    for (std::size_t i = 1; !protect && i < value.size(); ++i)
        protect = (value[i] == '#' || value[i] == ';') && space(value[i - 1]);
    if (!protect) return value;
    std::string out = quotedPrefix;
    for (char c : value)
    {
        switch (c)
        {
            case '\r': out += "\\r"; break;
            case '\n': out += "\\n"; break;
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            default: out += c;
        }
    }
    return out + '"';
}

bool decodeValue(const std::string& value, std::string& result)
{
    for (std::size_t i = sizeof(quotedPrefix) - 1; i < value.size(); ++i)
    {
        const char c = value[i];
        if (c == '"')
        {
            ++i;
            if (i == value.size()) return true;
            if (!std::isspace(static_cast<unsigned char>(value[i]))) return false;
            i = value.find_first_not_of(" \t\f\v", i);
            return i == std::string::npos || value[i] == '#' || value[i] == ';';
        }
        if (c != '\\') { result += c; continue; }
        if (++i == value.size()) return false;
        switch (value[i])
        {
            case 'r': result += '\r'; break;
            case 'n': result += '\n'; break;
            case '\\': case '"': result += value[i]; break;
            default: return false;
        }
    }
    return false;
}
thread_local unsigned callbackDepth = 0;
} // namespace

struct ConfigStore::CallbackSlot
{
    explicit CallbackSlot(ChangeCallback fn) : callback(std::move(fn)) {}
    const ChangeCallback callback;
    std::mutex mutex;
    std::condition_variable idle;
    bool enabled = true;
    std::size_t running = 0;
};

std::string ConfigStore::trim(const std::string& s)
{
    std::size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string ConfigStore::makeKey(const std::string& section, const std::string& key)
{
    return std::to_string(section.size()) + ":" + lowerCopy(section) + ":" + lowerCopy(key);
}

std::string ConfigStore::valueToString(std::int64_t v)
{
    return std::to_string(v);
}

std::string ConfigStore::valueToString(double v)
{
    std::ostringstream oss;
    oss.imbue(std::locale::classic());
    oss << std::setprecision(std::numeric_limits<double>::max_digits10) << v;
    return oss.str();
}

// 使用独立的 C 数值区域，不切换调用方的全局区域；保留原先 strtold 支持的数值语法。
bool ConfigStore::parseFloating(const std::string& text, long double& value)
{
    const char* begin = text.c_str();
    char* end = nullptr;
#ifdef _WIN32
    const auto numeric = ::_create_locale(LC_NUMERIC, "C");
#else
    const auto numeric = ::newlocale(LC_NUMERIC_MASK, "C", nullptr);
#endif
    if (!numeric) return false;
    const int saved = errno;
    errno = 0;
#ifdef _WIN32
    value = ::_strtod_l(begin, &end, numeric);
#else
    value = ::strtold_l(begin, &end, numeric);
#endif
    const bool valid = end != begin && end == begin + text.size() &&
                       (errno != ERANGE || value != 0) && std::isfinite(value);
#ifdef _WIN32
    ::_free_locale(numeric);
#else
    ::freelocale(numeric);
#endif
    errno = saved;
    return valid;
}

const std::string& ConfigStore::ensureSection(const std::string& section)
{
    const auto result = section_names_.emplace(lowerCopy(section), section);
    if (result.second) section_order_.push_back(section);
    return result.first->second;
}

// ---------- 解析/序列化 ----------

OpResult ConfigStore::loadFromString(const std::string& content)
{
    // 先解析到临时结构：任何一行出错都直接返回，旧配置完全不受影响（原子加载）。
    std::map<std::string, std::string> parsed_values;
    std::map<std::string, std::string> parsed_section_of_key;
    std::vector<std::string> new_sections;
    std::map<std::string, std::string> names;
    std::size_t startOffset = 0;
    if (content.size() >= 3 &&
        static_cast<unsigned char>(content[0]) == 0xEF &&
        static_cast<unsigned char>(content[1]) == 0xBB &&
        static_cast<unsigned char>(content[2]) == 0xBF)
    {
        startOffset = 3;
    }
    std::istringstream in(startOffset ? content.substr(startOffset) : content);
    std::string line, current_section;
    int lineno = 0;
    while (std::getline(in, line))
    {
        ++lineno;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::string t = trim(line);
        if (t.empty() || t[0] == ';' || t[0] == '#') continue;

        if (t.front() == '[')
        {
            std::string sectionText;
            if (t.back() == ']')
            {
                sectionText = t.substr(1, t.size() - 2);
            }
            else
            {
                const auto closePos = t.find(']');
                if (closePos == std::string::npos)
                    return Result::Err("无效节名，第 " + std::to_string(lineno) + " 行");
                const auto tail = trim(t.substr(closePos + 1));
                if (!tail.empty() && tail.front() != ';' && tail.front() != '#')
                    return Result::Err("无效节名，第 " + std::to_string(lineno) + " 行");
                sectionText = t.substr(1, closePos - 1);
            }
            current_section = trim(sectionText);
            if (current_section.empty() || current_section.find_first_of("\r\0", 0, 2) != std::string::npos)
                return Result::Err("无效节名，第 " + std::to_string(lineno) + " 行");
            const auto name = names.emplace(lowerCopy(current_section), current_section);
            if (name.second) new_sections.push_back(current_section);
            current_section = name.first->second;
            continue;
        }

        std::size_t eq = t.find('=');
        if (eq == std::string::npos)
            return Result::Err("无效配置行(缺少 =)，第 " + std::to_string(lineno) + " 行");
        std::string key = trim(t.substr(0, eq));
        std::string val = trim(t.substr(eq + 1));
        if (key.empty()) return Result::Err("空键名，第 " + std::to_string(lineno) + " 行");
        if (current_section.empty())
            return Result::Err("键出现在任何节之前，第 " + std::to_string(lineno) + " 行");

        if (!validName(current_section, key))
            return Result::Err("无效的节名或键名，第 " + std::to_string(lineno) + " 行");

        if (val.rfind(quotedPrefix, 0) == 0)
        {
            std::string decoded;
            if (!decodeValue(val, decoded))
                return Result::Err("无效的转义值，第 " + std::to_string(lineno) + " 行");
            val = std::move(decoded);
        }
        else
        {
            // 去掉行尾注释（仅当 ; 或 # 前有空白时才视作注释，避免误伤值中的字符）
            std::size_t comment = std::string::npos;
            for (std::size_t i = 0; i < val.size(); ++i)
            {
                if ((val[i] == ';' || val[i] == '#') && i > 0 &&
                    std::isspace(static_cast<unsigned char>(val[i - 1])))
                {
                    comment = i;
                    break;
                }
            }
            if (comment != std::string::npos) val = trim(val.substr(0, comment));
        }

        const auto k = makeKey(current_section, key);
        parsed_values[k] = val;
        parsed_section_of_key[k] = current_section;
    }

    CallbackList listeners;
    std::vector<ChangeEvent> events;
    {
        std::unique_lock<std::shared_mutex> lock(mtx_);
        listeners = snapshotCallbacks();
        if (!listeners.empty())
        {
            for (const auto& [key, value] : parsed_values)
            {
                const auto old = values_.find(key);
                if (old != values_.end() && old->second == value) continue;
                const auto& section = parsed_section_of_key.at(key);
                const bool added = old == values_.end();
                events.push_back({section, key.substr(makeKey(section, "").size()),
                                  added ? std::string{} : old->second, value,
                                  added ? ChangeEvent::Kind::Added : ChangeEvent::Kind::Updated});
            }
            for (const auto& [key, value] : values_)
            {
                if (parsed_values.count(key)) continue;
                const auto& section = section_of_key_.at(key);
                events.push_back({section, key.substr(makeKey(section, "").size()), value, {},
                                  ChangeEvent::Kind::Removed});
            }
        }
        values_.swap(parsed_values);
        section_of_key_.swap(parsed_section_of_key);
        section_order_.swap(new_sections);
        section_names_.swap(names);
        // 绑定仅含内置数值和 std::string 赋值，不调用用户回调。
        // 与提交、解绑使用同一把写锁，旧提交不能在解绑返回后写入。
        for (const auto& [key, binding] : bindings_)
        {
            const auto it = values_.find(key);
            if (it != values_.end()) binding(it->second);
        }
    }
    notify(listeners, events);
    return OpResult();
}

namespace
{
#ifdef _WIN32
bool utf8ToWide(const std::string& s, std::wstring& out)
{
    if (s.empty()) { out.clear(); return true; }
    const int needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(),
                                           static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) return false;
    out.resize(static_cast<std::size_t>(needed));
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(),
                               static_cast<int>(s.size()), out.data(), needed) == needed;
}
#endif

OpResult loadFileImpl(ConfigStore& store, const std::string& path, bool hasLimit, std::size_t maxBytes)
{
    if (path.empty() || path.find('\0') != std::string::npos)
        return Result::Err("无效配置文件路径: " + path);
    const auto close = [](std::FILE* f) { std::fclose(f); };
#ifdef _WIN32
    std::wstring widePath;
    std::FILE* rawFile = utf8ToWide(path, widePath) ? ::_wfopen(widePath.c_str(), L"rb")
                                                    : std::fopen(path.c_str(), "rb");
#else
    std::FILE* rawFile = std::fopen(path.c_str(), "rb");
#endif
    std::unique_ptr<std::FILE, decltype(close)> file(rawFile, close);
    if (!file) return Result::Err("无法打开配置文件: " + path);
    std::string content;
    char block[4096];
    std::size_t n;
    do
    {
        n = std::fread(block, 1, sizeof(block), file.get());
        if (hasLimit && n > maxBytes - content.size())
            return Result::Err("配置文件超过大小上限: " + path);
        content.append(block, n);
    } while (n == sizeof(block));
    const bool complete = std::feof(file.get()) && !std::ferror(file.get());
    if (std::fclose(file.release()) != 0 || !complete)
        return Result::Err("无法读取配置文件: " + path);
    // 在完整读取并关闭文件后才提交；用户回调的异常仍交给调用方处理。
    auto r = store.loadFromString(content);
    if (r.isErr()) return Result::Err(path + ": " + r.error());
    return OpResult();
}
} // namespace

OpResult ConfigStore::load(const std::string& path)
{
    return loadFileImpl(*this, path, false, 0);
}

OpResult ConfigStore::load(const std::string& path, std::size_t maxBytes)
{
    return loadFileImpl(*this, path, true, maxBytes);
}

std::string ConfigStore::toString() const
{
    std::shared_lock<std::shared_mutex> lk(mtx_);
    std::ostringstream out;
    // 按节分组，保持节的原始顺序
    std::map<std::string, std::vector<std::pair<std::string, std::string>>> by_section;
    for (const auto& [k, v] : values_)
    {
        std::string sec = section_of_key_.count(k) ? section_of_key_.at(k) : std::string{};
        const auto key = k.substr(makeKey(sec, "").size());
        by_section[sec].push_back({key, v});
    }
    for (const auto& sec : section_order_)
    {
        // 节名与键的生命周期不同；即使最后一个键已删除，仍应保留节和原始顺序。
        out << "[" << sec << "]\n";
        const auto it = by_section.find(sec);
        if (it != by_section.end())
            for (const auto& [k, v] : it->second) out << k << " = " << encodeValue(v) << "\n";
        out << '\n';
    }
    return out.str();
}

OpResult ConfigStore::save(const std::string& path) const
{
    const std::string text = toString();
    const auto failed = [&] { return Result::Err("无法保存配置文件: " + path); };
    if (path.empty() || path.find('\0') != std::string::npos) return failed();

#ifdef _WIN32
    std::wstring widePath;
    if (utf8ToWide(path, widePath))
    {
        const auto separator = widePath.find_last_of(L"/\\");
        const auto directory = separator == std::wstring::npos ? L"." : widePath.substr(0, separator + 1);
        wchar_t temporaryW[MAX_PATH]{};
        if (!GetTempFileNameW(directory.c_str(), L"lsx", 0, temporaryW)) return failed();
        auto* file = ::_wfopen(temporaryW, L"wb");
        if (!file)
        {
            ::_wremove(temporaryW);
            return failed();
        }
        bool ok = std::fwrite(text.data(), 1, text.size(), file) == text.size() &&
                  std::fflush(file) == 0;
        if (ok) ok = ::_commit(::_fileno(file)) == 0;
        if (std::fclose(file) != 0) ok = false;
        if (ok) ok = MoveFileExW(temporaryW, widePath.c_str(),
                                 MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
        if (!ok)
        {
            ::_wremove(temporaryW);
            return failed();
        }
        return OpResult();
    }
    const auto separator = path.find_last_of("/\\");
    const auto directory = separator == std::string::npos ? "." : path.substr(0, separator + 1);
    char temporary[MAX_PATH]{};
    if (!GetTempFileNameA(directory.c_str(), "lsx", 0, temporary)) return failed();
    auto* file = std::fopen(temporary, "wb");
#else
    // 与目标同目录且使用短临时名，避免长文件名触发 ENAMETOOLONG。
    const auto slash = path.find_last_of('/');
    const auto namePos = slash == std::string::npos ? 0 : slash + 1;
    const auto dirPath = slash == std::string::npos ? std::string(".")
                                                    : (slash == 0 ? std::string("/") : path.substr(0, slash));
    auto temporary = path.substr(0, namePos) + (path[namePos] == '.' ? "_lsxcfg.XXXXXX" : ".lsxcfg.XXXXXX");
    const int fd = ::mkstemp(temporary.data());
    if (fd < 0) return failed();
    const auto* temporary_path = temporary.c_str();

    struct stat original{};
    if (::lstat(path.c_str(), &original) == 0 &&
        (!S_ISREG(original.st_mode) || ::fchmod(fd, original.st_mode & 0777) != 0))
    {
        ::close(fd);
        std::remove(temporary_path);
        return failed();
    }
    auto* file = ::fdopen(fd, "wb");
    if (!file) ::close(fd);
#endif
#ifdef _WIN32
    const auto* temporary_path = temporary;
#endif
    if (!file)
    {
        std::remove(temporary_path);
        return failed();
    }
    bool ok = std::fwrite(text.data(), 1, text.size(), file) == text.size() &&
              std::fflush(file) == 0;
#ifdef _WIN32
    if (ok) ok = ::_commit(::_fileno(file)) == 0;
#else
    if (ok) ok = ::fsync(fd) == 0;
#endif
    if (std::fclose(file) != 0) ok = false;
#ifdef _WIN32
    if (ok) ok = MoveFileExA(temporary_path, path.c_str(),
                             MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    if (ok) ok = std::rename(temporary_path, path.c_str()) == 0;
    if (ok)
    {
#ifdef O_DIRECTORY
        const int dirFlags = O_RDONLY | O_DIRECTORY
#ifdef O_CLOEXEC
                           | O_CLOEXEC
#endif
            ;
        const int dirFd = ::open(dirPath.c_str(), dirFlags);
        if (dirFd >= 0)
        {
            (void)::fsync(dirFd);
            ::close(dirFd);
        }
#endif
    }
#endif
    if (!ok)
    {
        std::remove(temporary_path);
        return failed();
    }
    return OpResult();
}

// ---------- 类型安全读取 ----------

std::string ConfigStore::getString(const std::string& section, const std::string& key,
                                   const std::string& default_value) const
{
    std::shared_lock<std::shared_mutex> lk(mtx_);
    auto it = values_.find(makeKey(section, key));
    return it == values_.end() ? default_value : it->second;
}

std::int64_t ConfigStore::getInt(const std::string& section, const std::string& key,
                                 std::int64_t default_value) const
{
    return parseValue<std::int64_t>(getString(section, key), default_value);
}

double ConfigStore::getDouble(const std::string& section, const std::string& key,
                              double default_value) const
{
    return parseValue<double>(getString(section, key), default_value);
}

bool ConfigStore::getBool(const std::string& section, const std::string& key,
                          bool default_value) const
{
    return parseValue<bool>(getString(section, key), default_value);
}

// ---------- 写入 ----------

void ConfigStore::set(const std::string& section, const std::string& key,
                      const std::string& value)
{
    if (!validName(section, key)) throw std::invalid_argument("Invalid INI section or key");
    CallbackList listeners;
    std::vector<ChangeEvent> events;
    {
        std::unique_lock<std::shared_mutex> lk(mtx_);
        const auto k = makeKey(section, key);
        const auto old = values_.find(k);
        const bool added = old == values_.end();
        if (!callbacks_.empty() && (added || old->second != value))
        {
            listeners = snapshotCallbacks();
            events.push_back({section, key, added ? std::string{} : old->second, value,
                              added ? ChangeEvent::Kind::Added : ChangeEvent::Kind::Updated});
        }
        section_of_key_[k] = ensureSection(section);
        values_[k] = value;
        auto binding = bindings_.find(k);
        if (binding != bindings_.end()) binding->second(value);
    }
    notify(listeners, events);
}

void ConfigStore::set(const std::string& section, const std::string& key, std::int64_t value)
{
    set(section, key, valueToString(value));
}
void ConfigStore::set(const std::string& section, const std::string& key, double value)
{
    set(section, key, valueToString(value));
}
void ConfigStore::set(const std::string& section, const std::string& key, bool value)
{
    set(section, key, valueToString(value));
}

// ---------- 查询 ----------

bool ConfigStore::has(const std::string& section, const std::string& key) const
{
    std::shared_lock<std::shared_mutex> lk(mtx_);
    return values_.count(makeKey(section, key)) != 0;
}

bool ConfigStore::hasSection(const std::string& section) const
{
    std::shared_lock<std::shared_mutex> lk(mtx_);
    return section_names_.count(lowerCopy(section)) != 0;
}

bool ConfigStore::remove(const std::string& section, const std::string& key)
{
    CallbackList listeners;
    std::vector<ChangeEvent> events;
    {
        std::unique_lock<std::shared_mutex> lk(mtx_);
        const auto k = makeKey(section, key);
        auto it = values_.find(k);
        if (it == values_.end()) return false;
        listeners = snapshotCallbacks();
        if (!listeners.empty())
            events.push_back({section, key, it->second, {}, ChangeEvent::Kind::Removed});
        values_.erase(it);
        section_of_key_.erase(k);
    }
    notify(listeners, events);
    return true;
}

void ConfigStore::clear()
{
    std::unique_lock<std::shared_mutex> lk(mtx_);
    values_.clear();
    section_of_key_.clear();
    section_order_.clear();
    section_names_.clear();
    // 绑定保留：clear 后变量仍停留在上次同步值，重新 load/set 会再次同步
}

std::size_t ConfigStore::size() const
{
    std::shared_lock<std::shared_mutex> lk(mtx_);
    return values_.size();
}

std::vector<std::string> ConfigStore::sections() const
{
    std::shared_lock<std::shared_mutex> lk(mtx_);
    return section_order_;
}

std::vector<std::string> ConfigStore::keys(const std::string& section) const
{
    std::shared_lock<std::shared_mutex> lk(mtx_);
    std::vector<std::string> out;
    const auto prefix = makeKey(section, "");
    for (auto it = values_.lower_bound(prefix); it != values_.end() &&
         it->first.compare(0, prefix.size(), prefix) == 0; ++it)
        out.push_back(it->first.substr(prefix.size()));
    return out;
}

// ---------- 绑定 ----------

void ConfigStore::unbind(const std::string& section, const std::string& key)
{
    std::unique_lock<std::shared_mutex> lk(mtx_);
    bindings_.erase(makeKey(section, key));
}

void ConfigStore::unbindAll()
{
    std::unique_lock<std::shared_mutex> lk(mtx_);
    bindings_.clear();
}

// ---------- 变更通知 ----------

std::size_t ConfigStore::onChange(ChangeCallback cb)
{
    if (!cb) return 0;
    auto slot = std::make_shared<CallbackSlot>(std::move(cb));
    std::unique_lock<std::shared_mutex> lk(mtx_);
    if (next_cb_id_ == 0) return 0;
    const auto id = next_cb_id_++;
    callbacks_.emplace(id, slot);
    return id;
}

ConfigStore::CallbackList ConfigStore::snapshotCallbacks() const
{
    CallbackList snapshot;
    snapshot.reserve(callbacks_.size());
    for (const auto& entry : callbacks_) snapshot.push_back(entry.second);
    return snapshot;
}

void ConfigStore::notify(const CallbackList& callbacks, const std::vector<ChangeEvent>& events)
{
    std::exception_ptr failure;
    for (const auto& event : events)
    {
        for (const auto& slot : callbacks)
        {
            {
                std::lock_guard<std::mutex> guard(slot->mutex);
                if (!slot->enabled) continue;
                ++slot->running;
            }
            ++callbackDepth;
            try { slot->callback(event); }
            catch (...) { if (!failure) failure = std::current_exception(); }
            --callbackDepth;
            {
                std::lock_guard<std::mutex> guard(slot->mutex);
                if (--slot->running == 0 && !slot->enabled) slot->idle.notify_all();
            }
        }
    }
    // 数据已经提交。通知其余订阅者后，向写入方传播首个回调异常。
    if (failure) std::rethrow_exception(failure);
}

ConfigStore::SlotPtr ConfigStore::retireCallback(std::size_t id)
{
    SlotPtr slot;
    {
        std::unique_lock<std::shared_mutex> lk(mtx_);
        const auto it = callbacks_.find(id);
        if (it == callbacks_.end()) return {};
        slot = std::move(it->second);
        callbacks_.erase(it);
        std::lock_guard<std::mutex> guard(slot->mutex);
        slot->enabled = false;
    }
    return slot;
}

void ConfigStore::removeOnChange(std::size_t id)
{
    retireCallback(id);
}

bool ConfigStore::removeOnChangeAndWait(std::size_t id)
{
    if (callbackDepth != 0) return false; // 防止自等待及回调间相互等待
    auto slot = retireCallback(id);
    if (!slot) return false;
    std::unique_lock<std::mutex> lock(slot->mutex);
    slot->idle.wait(lock, [&] { return slot->running == 0; });
    return true;
}

} // namespace Config
} // namespace LSX_LIB
