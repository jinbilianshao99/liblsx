/**
 * @file test_result.cpp
 * @brief Result 模块深度测试：语义/值语义/void 特化/map/valueOr
 */
#include "../tests/test_framework.h"

#include <array>
#include <memory>
#include <string>
#include <utility>

#include "Result/Result.h"

using namespace LSX_LIB;

LSX_TEST(Result, OkCarriesValue) {
    auto r = Result::Result<int, std::string>(Result::Ok(42));
    LSX_EXPECT_TRUE(r.isOk());
    LSX_EXPECT_TRUE(!r.isErr());
    LSX_EXPECT_EQ(r.value(), 42);
}

LSX_TEST(Result, ErrCarriesError) {
    auto r = Result::Result<int, std::string>(Result::Err(std::string("boom")));
    LSX_EXPECT_TRUE(r.isErr());
    LSX_EXPECT_EQ(r.error(), std::string("boom"));
}

LSX_TEST(Result, DefaultErrorTypeIsString) {
    auto r = Result::Result<int>(Result::Err(std::string("default E")));
    LSX_EXPECT_EQ(r.error(), std::string("default E"));
}

LSX_TEST(Result, ValueOrReturnsFallbackOnErr) {
    auto ok = Result::Result<int>(Result::Ok(7));
    LSX_EXPECT_EQ(ok.valueOr(0), 7);

    auto err = Result::Result<int>(Result::Err(std::string("x")));
    LSX_EXPECT_EQ(err.valueOr(0), 0);
}

LSX_TEST(Result, MapTransformsValue) {
    auto r = Result::Result<int>(Result::Ok(21))
                 .map([](int v) { return v * 2; });
    LSX_EXPECT_TRUE(r.isOk());
    LSX_EXPECT_EQ(r.value(), 42);
}

LSX_TEST(Result, MapSkippedOnErr) {
    int calls = 0;
    auto r = Result::Result<int>(Result::Err(std::string("skip me")))
                 .map([&](int v) { ++calls; return v * 2; });
    LSX_EXPECT_EQ(calls, 0);
    LSX_EXPECT_TRUE(r.isErr());
    LSX_EXPECT_EQ(r.error(), std::string("skip me"));
}

LSX_TEST(Result, IdenticalValueAndErrorTypes) {
    using Text = Result::Result<std::string>;
    Text item = Result::Ok(std::string("value"));
    const Text original = item;
    item.value().append("!");
    LSX_EXPECT_EQ(item.valueOr("fallback"), "value!");
    LSX_EXPECT_EQ(original.value(), "value");
    const Text failure = Result::Err(std::string("value"));
    item = failure;
    LSX_EXPECT_TRUE(item.isErr() && !item.isOk());
    LSX_EXPECT_EQ(item.error(), "value");
    LSX_EXPECT_EQ(item.valueOr("fallback"), "fallback");
    const auto length = [](const std::string& text) { return text.size(); };
    const auto mapped = original.map(length);
    const auto skipped = item.map(length);
    LSX_EXPECT_TRUE(mapped.isOk() && mapped.value() == 5u);
    LSX_EXPECT_TRUE(skipped.isErr() && skipped.error() == "value");
    item = Result::Result<int>(Result::Ok(42)).map([](int v) { return std::to_string(v); });
    LSX_EXPECT_TRUE(item.isOk() && item.value() == "42");
}

LSX_TEST(Result, CustomErrorAndMoveOnlyValue) {
    enum class Error { NotFound };
    using Item = Result::Result<std::unique_ptr<int>, Error>;
    Item source = Result::Ok(std::make_unique<int>(42));
    Item dest = Result::Err(Error::NotFound);
    LSX_EXPECT_TRUE(dest.isErr() && dest.error() == Error::NotFound);
    dest = std::move(source);
    LSX_EXPECT_TRUE(dest.isOk() && dest.value() && *dest.value() == 42);
    const Result::Result<void, Error> failed = Result::Err(Error::NotFound);
    LSX_EXPECT_TRUE(failed.isErr() && failed.error() == Error::NotFound);
}

LSX_TEST(Result, VoidSpecializationSuccess) {
    Result::Result<void> r;   // 默认构造 = 成功
    LSX_EXPECT_TRUE(r.isOk());
    LSX_EXPECT_TRUE(!r.isErr());
}

LSX_TEST(Result, VoidSpecializationFailure) {
    Result::Result<void> r = Result::Err(std::string("io error"));
    LSX_EXPECT_TRUE(r.isErr());
    LSX_EXPECT_EQ(r.error(), std::string("io error"));
}

LSX_TEST(Result, VoidOkHelper) {
    auto r = Result::OkVoid();
    LSX_EXPECT_TRUE(r.isOk());
}

LSX_TEST(Result, CopyAndMoveSemantics) {
    auto r1 = Result::Result<std::shared_ptr<int>>(Result::Ok(std::make_shared<int>(5)));
    auto r2 = r1;   // 拷贝：shared_ptr 引用共享
    LSX_EXPECT_EQ(*r2.value(), 5);
    *r1.value() = 6;
    LSX_EXPECT_EQ(*r2.value(), 6);   // 同一对象

    auto r3 = std::move(r2);
    LSX_EXPECT_EQ(*r3.value(), 6);
}

LSX_TEST(Result, StructPayloadRoundtrip) {
    struct Rec { int id; std::string name; };
    auto r = Result::Result<Rec>(Result::Ok(Rec{1, "lsx"}));
    LSX_EXPECT_EQ(r.value().id, 1);
    LSX_EXPECT_EQ(r.value().name, std::string("lsx"));
}

LSX_TEST(Result, ChainedMapPattern) {
    // 解析 → 转换 → 使用的典型链
    auto parse = [](const std::string& s) -> Result::Result<int> {
        if (s == "42") return Result::Ok(42);
        return Result::Err(std::string("bad input: ") + s);
    };
    auto doubled = parse("42").map([](int v) { return v * 2; });
    LSX_EXPECT_EQ(doubled.value(), 84);

    auto failed = parse("x").map([](int v) { return v * 2; });
    LSX_EXPECT_TRUE(failed.isErr());
}

LSX_TEST(Result, BranchChangesAndAssignmentException)
{
    struct Risky {
        Risky() = default;
        Risky(const Risky&) = default;
        Risky& operator=(const Risky&) = default;
        Risky(Risky&&) noexcept(false) {}
        Risky& operator=(Risky&&) = default;
    };
    using Unsafe = Result::Result<int, Risky>;
    static_assert(std::is_copy_constructible_v<Unsafe> && std::is_move_constructible_v<Unsafe>);
    static_assert(!std::is_copy_assignable_v<Unsafe>);
    static_assert(!std::is_move_assignable_v<Unsafe>);
    static_assert(!std::is_move_assignable_v<Result::Result<Risky, int>>);
    struct Checked {
        explicit Checked(int n) : n(n) {}
        Checked(const Checked& other) : n(other.n) {
            if (n < 0) throw std::runtime_error("copy refused");
        }
        Checked(Checked&&) noexcept = default;
        Checked& operator=(const Checked&) = default;
        Checked& operator=(Checked&&) = default;
        int n;
    };
    using R = Result::Result<Checked, Checked>;
    R ok = Result::Ok(Checked(42));
    const R rejected = Result::Err(Checked(-1));
    bool threw = false;
    try { ok = rejected; } catch (const std::runtime_error&) { threw = true; }
    LSX_EXPECT_TRUE(threw && ok.isOk() && ok.value().n == 42);
    R err = Result::Err(Checked(3));
    const R invalid = Result::Ok(Checked(-1));
    threw = false;
    try { err = invalid; } catch (const std::runtime_error&) { threw = true; }
    LSX_EXPECT_TRUE(threw && err.isErr() && err.error().n == 3);
    ok = err;
    LSX_EXPECT_TRUE(ok.isErr() && ok.error().n == 3);
}

LSX_TEST(Result, VoidOnlyConstructsAnErrorWhenNeeded)
{
    struct Counted {
        explicit Counted(int& count) { ++count; }
    };
    int count = 0;
    Result::Result<void, Counted> ok;
    LSX_EXPECT_TRUE(ok.isOk() && count == 0);
    ok = Result::Err(Counted(count));
    LSX_EXPECT_TRUE(ok.isErr() && count == 1);
    ok = {};
    LSX_EXPECT_TRUE(ok.isOk() && count == 1);
    Result::Result<void, std::unique_ptr<int>> source = Result::Err(std::make_unique<int>(9));
    Result::Result<void, std::unique_ptr<int>> dest;
    dest = std::move(source);
    LSX_EXPECT_TRUE(dest.isErr() && *dest.error() == 9);
}

LSX_TEST(Result, RvalueMappingAndFallbackTransferOwnership)
{
    using Ptr = std::unique_ptr<int>;
    using R = Result::Result<Ptr, Ptr>;
    R success = Result::Ok(std::make_unique<int>(41));
    auto mapped = std::move(success).map([](Ptr p) { return *p + 1; });
    LSX_EXPECT_TRUE(mapped.isOk() && mapped.value() == 42);
    R failed = Result::Err(std::make_unique<int>(12));
    const auto skipped = std::move(failed).map([](Ptr) {});
    LSX_EXPECT_TRUE(skipped.isErr() && *skipped.error() == 12);
    R item = Result::Ok(std::make_unique<int>(8));
    LSX_EXPECT_EQ(*std::move(item).valueOr(nullptr), 8);
    R empty = Result::Err(std::make_unique<int>(3));
    LSX_EXPECT_EQ(*std::move(empty).valueOr(std::make_unique<int>(11)), 11);
}

LSX_TEST(Result, VoidAndReferenceMapAndSafeTemporaryAccess)
{
    using R = Result::Result<int>;
    static_assert(std::is_same_v<decltype(std::declval<R&&>().value()), int>);
    static_assert(std::is_same_v<decltype(std::declval<const R&&>().value()), int>);
    static_assert(std::is_same_v<decltype(std::declval<R&&>().error()), std::string>);
    static_assert(std::is_same_v<decltype(std::declval<Result::VoidResult&&>().error()), std::string>);
    int calls = 0;
    auto count = [&](int) { ++calls; };
    R item(std::in_place, 42);
    LSX_EXPECT_TRUE(item.map(count).isOk());
    R err = Result::Err(std::string("skipped"));
    LSX_EXPECT_TRUE(err.map(count).isErr() && calls == 1);
    auto copy = item.map([](const int& n) -> const int& { return n; });
    static_assert(std::is_same_v<decltype(copy), R>);
    item.value() = 7;
    LSX_EXPECT_EQ(copy.value(), 42);
}

LSX_TEST(Result, ArraySnapshotAndExplicitBorrow)
{
    // 原生数组引用的编译期拒绝另见 check_result_arrays.sh。
    using Bytes = std::array<unsigned char, 2>;
    struct Packet { unsigned char bytes[2]{1, 2}; Bytes owned{1, 2}; };
    using R = Result::Result<Packet>;
    R source(std::in_place);
    auto snapshot = [](const Packet& p) { return Bytes{p.bytes[0], p.bytes[1]}; };
    const auto copied = source.map(snapshot);
    const auto owned = source.map(&Packet::owned);
    const auto temporary = R(std::in_place).map(snapshot);
    const auto pointer = source.map([](const Packet& p) { return &p.bytes[0]; });
    static_assert(std::is_same_v<decltype(owned), const Result::Result<Bytes>>);
    static_assert(std::is_same_v<decltype(pointer), const Result::Result<const unsigned char*>>);
    source.value().bytes[0] = source.value().owned[0] = 7;
    LSX_EXPECT_TRUE(copied.value()[0] == 1 && owned.value()[0] == 1);
    LSX_EXPECT_TRUE(temporary.value()[0] == 1 && temporary.value()[1] == 2);
    LSX_EXPECT_TRUE(pointer.value()[0] == 7);  // source 仍在生存期内
}

LSX_TEST(Result, CopyOnlyErrorMap)
{
    struct CopyOnly {
        int code;
        int& copies;
        CopyOnly(int code, int& copies) : code(code), copies(copies) {}
        CopyOnly(const CopyOnly& e) : code(e.code), copies(e.copies) { ++copies; }
        CopyOnly(CopyOnly&&) = delete;
    };
    using R = Result::Result<int, CopyOnly>;
    static_assert(!std::is_move_constructible_v<CopyOnly>);
    const R ok(std::in_place, 21);
    const auto twice = [](int n) { return n * 2; };
    LSX_EXPECT_EQ(ok.map(twice).value(), 42);
    LSX_EXPECT_TRUE(ok.map([](int) {}).isOk());

    int copies = 0, calls = 0;
    const CopyOnly reason(23, copies);
    R failed = Result::Err(reason);
    copies = 0;
    const auto mapped = failed.map([&](int) { ++calls; return 0L; });
    const auto skipped = failed.map([&](int) { ++calls; });
    LSX_EXPECT_TRUE(copies == 2 && calls == 0);
    LSX_EXPECT_TRUE(failed.error().code == 23 && mapped.isErr() && mapped.error().code == 23);
    LSX_EXPECT_TRUE(skipped.isErr() && skipped.error().code == 23);
    const auto last = std::move(failed).map(twice).map([](int) {}).error();
    LSX_EXPECT_EQ(last.code, 23);
}

LSX_TEST(Result, ErrorMapRespectsMoveExceptions)
{
    struct Error {
        bool& throwOnMove;
        explicit Error(bool& flag) : throwOnMove(flag) {}
        Error(const Error&) = default;
        Error(Error&& e) : throwOnMove(e.throwOnMove) {
            if (throwOnMove) throw std::runtime_error("move refused");
        }
    };
    bool refuse = false;
    using R = Result::Result<int, Error>;
    R failed = Result::Err(Error(refuse));
    refuse = true;
    LSX_EXPECT_TRUE(failed.map([](int) { return 0L; }).isErr());
    LSX_EXPECT_TRUE(failed.map([](int) {}).isErr());
    bool threw = false;
    try { (void)std::move(failed).map([](int) {}); }
    catch (const std::runtime_error&) { threw = true; }
    LSX_EXPECT_TRUE(threw && failed.isErr());
}

LSX_TEST(Result, ConvertingCtorsSameTypeAndCombinators) {
    struct CopyOnly {
        int v;
        explicit CopyOnly(int x) : v(x) {}
        CopyOnly(const CopyOnly&) = default;
        CopyOnly(CopyOnly&&) = delete;
        CopyOnly& operator=(const CopyOnly&) = delete;
    };
    Result::Result<CopyOnly, int> co = Result::Ok(CopyOnly(7));
    LSX_EXPECT_TRUE(co.isOk() && co.value().v == 7);

    // Converting Ok("hi") -> Result<std::string, int>
    Result::Result<std::string, int> conv = Result::Ok("hi");
    LSX_EXPECT_TRUE(conv.isOk() && conv.value() == "hi");

    // Same type T == E remains unambiguous
    Result::Result<std::string, std::string> sameOk = Result::Ok(std::string("ok"));
    Result::Result<std::string, std::string> sameErr = Result::Err(std::string("err"));
    LSX_EXPECT_TRUE(sameOk.isOk() && sameOk.value() == "ok");
    LSX_EXPECT_TRUE(sameErr.isErr() && sameErr.error() == "err");

    // Lazy valueOr + andThen + mapError + orElse
    auto chained = Result::Result<int, int>(Result::Ok(10))
        .andThen([](int x) -> Result::Result<int, int> { return Result::Ok(x * 2); })
        .mapError([](int e) { return std::to_string(e); });
    LSX_EXPECT_TRUE(chained.isOk() && chained.value() == 20);

    auto recovered = Result::Result<int, int>(Result::Err(5))
        .orElse([](int e) -> Result::Result<int, std::string> { return Result::Ok(e + 1); });
    LSX_EXPECT_TRUE(recovered.isOk() && recovered.value() == 6);

    auto vm = Result::OkVoid<int>().map([] { return 99; });
    LSX_EXPECT_TRUE(vm.isOk() && vm.value() == 99);
}
