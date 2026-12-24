/**
 * @file Result.h
 * @brief LIBLSX 工具库 - Result 统一错误处理类型
 * @details 提供 LSX_LIB::Result 命名空间下的 Result<T, E>：
 *          值或错误的二者取一（C++17 没有 std::expected 的过渡方案）。
 *          支持 copy-only 类型、SFINAE 转换构造、惰性 valueOr 及 map/andThen/mapError/orElse 链式组合。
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

namespace detail {
// 具名结果的 map 从 const 引用复制；消耗值/错误时仅在移动构造不可用时退回复制。
// 可抛出的移动仍按移动语义处理，不改变异常传播。
template <typename X>
decltype(auto) transferPayload(X& x) noexcept
{
    if constexpr (std::is_const_v<X> || !std::is_move_constructible_v<X>)
        return std::as_const(x);
    else
        return std::move(x);
}

template <typename X>
decltype(auto) transferError(X& error) noexcept
{
    return transferPayload(error);
}
} // namespace detail

/// 构造成功分支的标签类型
template <typename T>
struct OkTag
{
    T value;
    explicit OkTag(const T& v) : value(v) {}
    explicit OkTag(T&& v) : value(detail::transferPayload(v)) {}
};

/// 构造失败分支的标签类型
template <typename E>
struct ErrTag
{
    E error;
    explicit ErrTag(const E& e) : error(e) {}
    explicit ErrTag(E&& e) : error(detail::transferPayload(e)) {}
};

/// Ok(value) 辅助函数（推导 T）
template <typename T>
OkTag<std::decay_t<T>> Ok(T&& v)
{
    return OkTag<std::decay_t<T>>(std::forward<T>(v));
}

/// Err(error) 辅助函数（推导 E）
template <typename E>
ErrTag<std::decay_t<E>> Err(E&& e)
{
    return ErrTag<std::decay_t<E>>(std::forward<E>(e));
}

namespace detail {
// 保持“值或错误”二态。若不能保证移动构造不抛出，则仅允许构造新结果，避免赋值产生失值状态。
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

template <typename X>
struct is_result : std::false_type {};
} // namespace detail

/**
 * @class Result
 * @brief 值或错误的二者取一，成功值与错误可同型。只访问当前分支。
 */
template <typename T, typename E = std::string>
class [[nodiscard]] Result
    : private detail::AssignmentGuard<std::is_nothrow_move_constructible_v<T> &&
                                      std::is_nothrow_move_constructible_v<E>>
{
public:
    Result(OkTag<T> ok) : storage_(std::in_place_index<0>, detail::transferPayload(ok.value)) {}
    Result(ErrTag<E> err) : storage_(std::in_place_index<1>, detail::transferPayload(err.error)) {}

    /// 从兼容类型 OkTag<U> 隐式转换（避免 T==E 时产生歧义）。
    template <typename U, typename = std::enable_if_t<
        !std::is_same_v<std::decay_t<U>, T> && std::is_constructible_v<T, U>>>
    Result(OkTag<U> ok) : storage_(std::in_place_index<0>, detail::transferPayload(ok.value)) {}

    /// 从兼容类型 ErrTag<U> 隐式转换（避免 T==E 时产生歧义）。
    template <typename U, typename = std::enable_if_t<
        !std::is_same_v<std::decay_t<U>, E> && std::is_constructible_v<E, U>>>
    Result(ErrTag<U> err) : storage_(std::in_place_index<1>, detail::transferPayload(err.error)) {}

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
    T value() && { return detail::transferPayload(this->value()); }
    T value() const && { return this->value(); }

    const E& error() const &
    {
        assert(isErr() && "Result::error() called on Ok state");
        return std::get<1>(storage_);
    }

    E error() &&
    {
        assert(isErr() && "Result::error() called on Ok state");
        return detail::transferPayload(std::get<1>(storage_));
    }
    E error() const && { return this->error(); }

    /// 惰性默认值：仅在 Err 分支时才从 fallback 构造 T。
    template <typename U = T>
    T valueOr(U&& fallback) const &
    {
        if (isOk()) return value();
        return static_cast<T>(std::forward<U>(fallback));
    }

    template <typename U = T>
    T valueOr(U&& fallback) &&
    {
        if (isOk()) return detail::transferPayload(std::get<0>(storage_));
        return static_cast<T>(std::forward<U>(fallback));
    }

    /// 左值借用成功值并复制错误，右值支持转移所有权。
    template <typename Fn>
    auto map(Fn&& fn) const & { return mapImpl(*this, std::forward<Fn>(fn)); }

    template <typename Fn>
    auto map(Fn&& fn) && { return mapImpl(std::move(*this), std::forward<Fn>(fn)); }

    /// 成功时调用返回 Result<U, E> 的函数；失败时透传错误。
    template <typename Fn>
    auto andThen(Fn&& fn) const & { return andThenImpl(*this, std::forward<Fn>(fn)); }

    template <typename Fn>
    auto andThen(Fn&& fn) && { return andThenImpl(std::move(*this), std::forward<Fn>(fn)); }

    /// 失败时转换错误类型；成功时透传值。
    template <typename Fn>
    auto mapError(Fn&& fn) const & { return mapErrorImpl(*this, std::forward<Fn>(fn)); }

    template <typename Fn>
    auto mapError(Fn&& fn) && { return mapErrorImpl(std::move(*this), std::forward<Fn>(fn)); }

    /// 失败时调用恢复函数（返回 Result<T, E2>）；成功时透传值。
    template <typename Fn>
    auto orElse(Fn&& fn) const & { return orElseImpl(*this, std::forward<Fn>(fn)); }

    template <typename Fn>
    auto orElse(Fn&& fn) && { return orElseImpl(std::move(*this), std::forward<Fn>(fn)); }

private:
    template <typename, typename> friend class Result;
    template <typename Error>
    Result(std::in_place_index_t<1>, Error&& error)
        : storage_(std::in_place_index<1>, std::forward<Error>(error)) {}

    template <typename Self, typename Fn>
    static auto mapImpl(Self&& self, Fn&& fn)
    {
        using Arg = decltype(std::get<0>(std::forward<Self>(self).storage_));
        using Raw = std::invoke_result_t<Fn, Arg>;
        static_assert(!std::is_array_v<std::remove_reference_t<Raw>>,
                      "Result::map cannot implicitly decay an array; return std::array by value "
                      "or explicitly return a pointer with a valid lifetime");
        using U = std::decay_t<Raw>;
        if (self.isErr())
            return Result<U, E>(std::in_place_index<1>,
                                detail::transferPayload(std::get<1>(self.storage_)));
        if constexpr (std::is_void_v<U>)
        {
            std::invoke(std::forward<Fn>(fn), std::get<0>(std::forward<Self>(self).storage_));
            return Result<void, E>();
        }
        else
        {
            return Result<U, E>(std::in_place, std::invoke(std::forward<Fn>(fn),
                               std::get<0>(std::forward<Self>(self).storage_)));
        }
    }

    template <typename Self, typename Fn>
    static auto andThenImpl(Self&& self, Fn&& fn)
    {
        using Arg = decltype(std::get<0>(std::forward<Self>(self).storage_));
        using Ret = std::decay_t<std::invoke_result_t<Fn, Arg>>;
        static_assert(detail::is_result<Ret>::value, "Result::andThen callback must return a Result");
        if (self.isErr())
            return Ret(std::in_place_index<1>, detail::transferPayload(std::get<1>(self.storage_)));
        return std::invoke(std::forward<Fn>(fn), std::get<0>(std::forward<Self>(self).storage_));
    }

    template <typename Self, typename Fn>
    static auto mapErrorImpl(Self&& self, Fn&& fn)
    {
        using EArg = decltype(std::get<1>(std::forward<Self>(self).storage_));
        using E2 = std::decay_t<std::invoke_result_t<Fn, EArg>>;
        if (self.isOk())
            return Result<T, E2>(std::in_place, std::get<0>(std::forward<Self>(self).storage_));
        return Result<T, E2>(std::in_place_index<1>,
                             std::invoke(std::forward<Fn>(fn), std::get<1>(std::forward<Self>(self).storage_)));
    }

    template <typename Self, typename Fn>
    static auto orElseImpl(Self&& self, Fn&& fn)
    {
        using EArg = decltype(std::get<1>(std::forward<Self>(self).storage_));
        using Ret = std::decay_t<std::invoke_result_t<Fn, EArg>>;
        static_assert(detail::is_result<Ret>::value, "Result::orElse callback must return a Result");
        if (self.isOk())
            return Ret(std::in_place, std::get<0>(std::forward<Self>(self).storage_));
        return std::invoke(std::forward<Fn>(fn), std::get<1>(std::forward<Self>(self).storage_));
    }

    std::variant<T, E> storage_;
};

/// 无值特化：成功时不构造 E，错误时才占用该槽位。
template <typename E>
class [[nodiscard]] Result<void, E>
{
public:
    Result() noexcept = default;
    Result(ErrTag<E> err) : storage_(std::in_place, detail::transferPayload(err.error)) {}

    template <typename U, typename = std::enable_if_t<
        !std::is_same_v<std::decay_t<U>, E> && std::is_constructible_v<E, U>>>
    Result(ErrTag<U> err) : storage_(std::in_place, detail::transferPayload(err.error)) {}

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
        return detail::transferPayload(storage_.value());
    }
    E error() const && { return this->error(); }

    template <typename Fn>
    auto map(Fn&& fn) const & { return mapImpl(*this, std::forward<Fn>(fn)); }

    template <typename Fn>
    auto map(Fn&& fn) && { return mapImpl(std::move(*this), std::forward<Fn>(fn)); }

    template <typename Fn>
    auto andThen(Fn&& fn) const & { return andThenImpl(*this, std::forward<Fn>(fn)); }

    template <typename Fn>
    auto andThen(Fn&& fn) && { return andThenImpl(std::move(*this), std::forward<Fn>(fn)); }

    template <typename Fn>
    auto mapError(Fn&& fn) const & { return mapErrorImpl(*this, std::forward<Fn>(fn)); }

    template <typename Fn>
    auto mapError(Fn&& fn) && { return mapErrorImpl(std::move(*this), std::forward<Fn>(fn)); }

    template <typename Fn>
    auto orElse(Fn&& fn) const & { return orElseImpl(*this, std::forward<Fn>(fn)); }

    template <typename Fn>
    auto orElse(Fn&& fn) && { return orElseImpl(std::move(*this), std::forward<Fn>(fn)); }

private:
    template <typename, typename> friend class Result;
    template <typename Error>
    Result(std::in_place_index_t<1>, Error&& error)
        : storage_(std::in_place, std::forward<Error>(error)) {}

    template <typename Self, typename Fn>
    static auto mapImpl(Self&& self, Fn&& fn)
    {
        using U = std::decay_t<std::invoke_result_t<Fn>>;
        if (self.isErr())
            return Result<U, E>(std::in_place_index<1>, detail::transferPayload(self.storage_.value()));
        if constexpr (std::is_void_v<U>)
        {
            std::invoke(std::forward<Fn>(fn));
            return Result<void, E>();
        }
        else
        {
            return Result<U, E>(std::in_place, std::invoke(std::forward<Fn>(fn)));
        }
    }

    template <typename Self, typename Fn>
    static auto andThenImpl(Self&& self, Fn&& fn)
    {
        using Ret = std::decay_t<std::invoke_result_t<Fn>>;
        static_assert(detail::is_result<Ret>::value, "Result::andThen callback must return a Result");
        if (self.isErr())
            return Ret(std::in_place_index<1>, detail::transferPayload(self.storage_.value()));
        return std::invoke(std::forward<Fn>(fn));
    }

    template <typename Self, typename Fn>
    static auto mapErrorImpl(Self&& self, Fn&& fn)
    {
        using EArg = decltype((std::forward<Self>(self).storage_.value()));
        using E2 = std::decay_t<std::invoke_result_t<Fn, EArg>>;
        if (self.isOk()) return Result<void, E2>();
        return Result<void, E2>(std::in_place_index<1>,
                                std::invoke(std::forward<Fn>(fn), std::forward<Self>(self).storage_.value()));
    }

    template <typename Self, typename Fn>
    static auto orElseImpl(Self&& self, Fn&& fn)
    {
        using EArg = decltype((std::forward<Self>(self).storage_.value()));
        using Ret = std::decay_t<std::invoke_result_t<Fn, EArg>>;
        static_assert(detail::is_result<Ret>::value, "Result::orElse callback must return a Result");
        if (self.isOk()) return Ret();
        return std::invoke(std::forward<Fn>(fn), std::forward<Self>(self).storage_.value());
    }

    std::optional<E> storage_;
};

namespace detail {
template <typename T, typename E>
struct is_result<Result<T, E>> : std::true_type {};
} // namespace detail

/// Result<void> 便利别名（默认 string 错误）
using VoidResult = Result<void, std::string>;

/// Result<void> 的 Ok 构造辅助
inline Result<void, std::string> OkVoid() { return Result<void, std::string>(); }

template <typename E>
inline Result<void, E> OkVoid() { return Result<void, E>(); }

} // namespace Result
} // namespace LSX_LIB
