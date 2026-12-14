/**
 * @file Result.h
 * @brief LIBLSX 工具库 - Result 统一错误处理类型
 * @details 提供 LSX_LIB::Result 命名空间下的 Result<T, E>：
 *          值或错误的二者取一（C++17 没有 std::expected 的过渡方案）。
 *
 * 设计目标：统一库内"bool + 输出参数"/"魔法返回值"等不一致的错误风格。
 *
 * @author 连思鑫（jinbilianshao）
 * @date 2026-11-10
 * @version 1.0
 *
 * ### 使用示例
 * @code
 * LSX_LIB::Result::Result<int, std::string> parse(const char* s);
 *
 * auto r = parse("42");
 * if (r.isOk()) {
 *     use(r.value());          // 42
 * } else {
 *     log(r.error());          // 错误信息
 * }
 *
 * // void 特化：只关心成败
 * LSX_LIB::Result::Result<void> save();
 * if (save().isErr()) { handle(); }
 *
 * // valueOr：失败给默认值
 * int port = parse_port(cfg).valueOr(8080);
 * @endcode
 
 *
 * ### 线程安全 (@thread_safety)
 * Result 值语义，多线程各自持有各自的实例即可；无共享状态。
 */
#pragma once

#include <cassert>
#include <functional>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>

namespace LSX_LIB {
namespace Result {

/// 构造成功分支的标签类型
template <typename T>
struct OkTag
{
    T value;
    explicit OkTag(const T& v) : value(v) {}
    explicit OkTag(T&& v) : value(std::move(v)) {}
};

namespace detail {
// 具名结果的 map 从 const E& 复制；消耗错误时仅在移动构造不可用时退回复制。
// 可抛出的移动仍按移动语义处理，不改变异常传播。
template <typename E>
decltype(auto) transferError(E& error) noexcept
{
    if constexpr (std::is_const_v<E> || !std::is_move_constructible_v<E>)
        return std::as_const(error);
    else
        return std::move(error);
}
} // namespace detail

/// 构造失败分支的标签类型
template <typename E>
struct ErrTag
{
    E error;
    explicit ErrTag(const E& e) : error(e) {}
    explicit ErrTag(E&& e) : error(detail::transferError(e)) {}
};

/// Ok(value) 辅助函数（推导 T）
template <typename T>
OkTag<T> Ok(T v)
{
    return OkTag<T>(std::move(v));
}

/// Err(error) 辅助函数（推导 E）
template <typename E>
ErrTag<E> Err(E e)
{
    return ErrTag<E>(std::move(e));
}

namespace detail {
// 保持“值或错误”二态。分支切换时，variant 可先拷贝临时值再无异常地移动。
// 若不能保证移动构造不抛出，则仅允许构造新结果，避免赋值产生失值状态。
template <bool Safe>
struct AssignmentGuard {};

template <>
struct AssignmentGuard<false>
{
    AssignmentGuard() = default;
    AssignmentGuard(const AssignmentGuard&) = default;
    AssignmentGuard(AssignmentGuard&&) = default;
    AssignmentGuard& operator=(const AssignmentGuard&) = delete;
    AssignmentGuard& operator=(AssignmentGuard&&) = delete;
};
} // namespace detail

/**
 * @class Result
 * @brief 值或错误的二者取一，成功值与错误可同型。只访问当前分支。
 * @tparam T 成功值类型
 * @tparam E 错误类型（默认 std::string）
 */
template <typename T, typename E = std::string>
class [[nodiscard]] Result
    : private detail::AssignmentGuard<std::is_nothrow_move_constructible_v<T> &&
                                      std::is_nothrow_move_constructible_v<E>>
{
public:
    Result(OkTag<T> ok) : storage_(std::in_place_index<0>, std::move(ok.value)) {}
    Result(ErrTag<E> err) : storage_(std::in_place_index<1>, detail::transferError(err.error)) {}

    /// 直接构造成功值，无需经过标签或额外移动。
    template <typename... Args>
    explicit Result(std::in_place_t, Args&&... args)
        : storage_(std::in_place_index<0>, std::forward<Args>(args)...) {}

    bool isOk() const noexcept { return storage_.index() == 0; }
    bool isErr() const noexcept { return storage_.index() == 1; }

    const T& value() const &
    {
        assert(isOk() && "Result::value() called on Err state");
        return std::get<0>(storage_);
    }

    T& value() &
    {
        assert(isOk() && "Result::value() called on Err state");
        return std::get<0>(storage_);
    }

    // 临时对象按值返回，避免把内部成员的引用带出完整表达式。
    T value() && { return std::move(this->value()); }
    T value() const && { return this->value(); }

    const E& error() const &
    {
        assert(isErr() && "Result::error() called on Ok state");
        return std::get<1>(storage_);
    }

    E error() &&
    {
        assert(isErr() && "Result::error() called on Ok state");
        return detail::transferError(std::get<1>(storage_));
    }
    E error() const && { return this->error(); }

    T valueOr(T fallback) const &
    {
        if (isOk()) return value();
        return fallback;
    }

    T valueOr(T fallback) &&
    {
        if (isOk()) return std::move(*this).value();
        return fallback;
    }

    /// 左值借用成功值并复制错误，右值支持转移所有权。
    template <typename Fn>
    auto map(Fn&& fn) const &
    {
        return mapImpl(*this, std::forward<Fn>(fn));
    }

    template <typename Fn>
    auto map(Fn&& fn) &&
    {
        return mapImpl(std::move(*this), std::forward<Fn>(fn));
    }

private:
    // 不经拥有型 ErrTag 中转，直接从源错误构造目标分支（包括 void 特化）。
    template <typename, typename> friend class Result;
    template <typename Error>
    Result(std::in_place_index_t<1>, Error&& error)
        : storage_(std::in_place_index<1>, std::forward<Error>(error)) {}

    template <typename Self, typename Fn>
    static auto mapImpl(Self&& self, Fn&& fn)
    {
        using Arg = decltype(std::get<0>(std::forward<Self>(self).storage_));
        // 引用结果保存为独立的值；显式借用可让回调返回 std::reference_wrapper。
        using Raw = std::invoke_result_t<Fn, Arg>;
        static_assert(!std::is_array_v<std::remove_reference_t<Raw>>,
                      "Result::map cannot implicitly decay an array; return std::array by value "
                      "or explicitly return a pointer with a valid lifetime");
        using U = std::decay_t<Raw>;
        if (self.isErr())
            return Result<U, E>(std::in_place_index<1>,
                                detail::transferError(std::get<1>(self.storage_)));
        if constexpr (std::is_void_v<U>) {
            std::invoke(std::forward<Fn>(fn), std::get<0>(std::forward<Self>(self).storage_));
            return Result<void, E>();
        } else {
            return Result<U, E>(std::in_place, std::invoke(std::forward<Fn>(fn),
                               std::get<0>(std::forward<Self>(self).storage_)));
        }
    }

    std::variant<T, E> storage_;
};

/// 无值特化：成功时不构造 E，错误时才占用该槽位。
template <typename E>
class [[nodiscard]] Result<void, E>
{
public:
    Result() noexcept = default;
    Result(ErrTag<E> err) : storage_(std::in_place, detail::transferError(err.error)) {}

    bool isOk() const noexcept { return !storage_; }
    bool isErr() const noexcept { return storage_.has_value(); }

    const E& error() const &
    {
        assert(isErr() && "Result::error() called on Ok state");
        return storage_.value();
    }

    E error() &&
    {
        assert(isErr() && "Result::error() called on Ok state");
        return detail::transferError(storage_.value());
    }
    E error() const && { return this->error(); }

private:
    template <typename, typename> friend class Result;
    template <typename Error>
    Result(std::in_place_index_t<1>, Error&& error)
        : storage_(std::in_place, std::forward<Error>(error)) {}

    std::optional<E> storage_;
};

/// Result<void> 便利别名（默认 string 错误）
using VoidResult = Result<void, std::string>;

/// Result<void> 的 Ok 构造辅助
inline Result<void, std::string> OkVoid() { return Result<void, std::string>(); }

} // namespace Result
} // namespace LSX_LIB
