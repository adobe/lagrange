/*
 * Copyright 2022 Adobe. All rights reserved.
 * This file is licensed to you under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License. You may obtain a copy
 * of the License at http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software distributed under
 * the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR REPRESENTATIONS
 * OF ANY KIND, either express or implied. See the License for the specific language
 * governing permissions and limitations under the License.
 */
#include <lagrange/testing/common.h>

#include <lagrange/utils/SmallVector.h>

#include <catch2/benchmark/catch_benchmark.hpp>
#include <catch2/benchmark/catch_constructor.hpp>

#include <functional>
#include <string>
#include <type_traits>

namespace {
constexpr size_t SMALL_SIZE = 4;
constexpr size_t LARGE_SIZE = 400000;
} // namespace

TEST_CASE("utils-SmallVector", "[utils][SmallVector]")
{
    using namespace lagrange;

    SmallVector<int, SMALL_SIZE> v = {0, 1, 2, 3};
    REQUIRE(v.size() == SMALL_SIZE);
    for (size_t i = 0; i < SMALL_SIZE; ++i) REQUIRE(v[i] == (int)i);

    v.push_back(4);
    REQUIRE(v.size() == SMALL_SIZE + 1);
    for (size_t i = 0; i < SMALL_SIZE + 1; ++i) REQUIRE(v[i] == (int)i);

    SmallVector<int, SMALL_SIZE> w;
    REQUIRE(w.empty());
    std::swap(v, w);
    REQUIRE(v.empty());
    REQUIRE(w.size() == SMALL_SIZE + 1);
}

namespace {

template <typename T, size_t N>
bool uses_inline_buffer(const lagrange::SmallVector<T, N>& v)
{
    const auto* begin = reinterpret_cast<const unsigned char*>(&v);
    const auto* end = begin + sizeof(v);
    const auto* data = reinterpret_cast<const unsigned char*>(v.data());
    return std::less_equal<>()(begin, data) && std::less<>()(data, end);
}

} // namespace

TEST_CASE("utils-SmallVector-inline-buffer", "[utils][SmallVector]")
{
    using namespace lagrange;
    using Vec = SmallVector<std::string, SMALL_SIZE>;

    auto make_values = [](size_t n) {
        Vec v;
        for (size_t i = 0; i < n; ++i) v.push_back(std::string(32, char('a' + i)));
        return v;
    };
    auto check_values = [](const Vec& v, size_t n) {
        REQUIRE(v.size() == n);
        for (size_t i = 0; i < n; ++i) REQUIRE(v[i] == std::string(32, char('a' + i)));
    };

    SECTION("default construction")
    {
        // The inline buffer must belong to the container itself, not to a temporary allocator
        // copy made by the standard library (e.g. libc++'s __split_buffer in reserve()).
        Vec v;
        REQUIRE(v.capacity() == SMALL_SIZE);
        REQUIRE(uses_inline_buffer(v));
        v = make_values(SMALL_SIZE);
        REQUIRE(uses_inline_buffer(v));
        check_values(v, SMALL_SIZE);
    }

    SECTION("grow and shrink")
    {
        Vec v = make_values(SMALL_SIZE);
        v.push_back(std::string(32, char('a' + SMALL_SIZE)));
        REQUIRE(!uses_inline_buffer(v));
        check_values(v, SMALL_SIZE + 1);
        v.pop_back();
        v.shrink_to_fit();
        check_values(v, SMALL_SIZE);
    }

    SECTION("copy and move")
    {
        for (size_t n : {size_t(0), size_t(2), SMALL_SIZE, SMALL_SIZE + 3}) {
            Vec v = make_values(n);
            Vec copied(v);
            check_values(copied, n);
            REQUIRE(uses_inline_buffer(copied) == (n <= SMALL_SIZE));

            Vec assigned = make_values(1);
            assigned = v;
            check_values(assigned, n);

            Vec moved(std::move(copied));
            check_values(moved, n);
            REQUIRE(uses_inline_buffer(moved) == (n <= SMALL_SIZE));

            Vec move_assigned = make_values(SMALL_SIZE + 1);
            move_assigned = std::move(moved);
            check_values(move_assigned, n);
        }
    }

    SECTION("swap")
    {
        Vec a = make_values(2);
        Vec b = make_values(SMALL_SIZE + 2);
        swap(a, b);
        check_values(a, SMALL_SIZE + 2);
        check_values(b, 2);
        std::swap(a, b);
        check_values(a, 2);
        check_values(b, SMALL_SIZE + 2);
        // Member swap must not fall back to std::vector::swap, which would exchange pointers
        // into each container's inline buffer.
        a.swap(b);
        check_values(a, SMALL_SIZE + 2);
        check_values(b, 2);

        Vec c = make_values(1);
        Vec d = make_values(3);
        c.swap(d);
        check_values(c, 3);
        check_values(d, 1);
        REQUIRE(uses_inline_buffer(c));
        REQUIRE(uses_inline_buffer(d));
    }

    SECTION("vector of small vectors")
    {
        std::vector<Vec> vs;
        for (size_t i = 0; i < 20; ++i) vs.push_back(make_values(i % (SMALL_SIZE + 2)));
        for (size_t i = 0; i < 20; ++i) check_values(vs[i], i % (SMALL_SIZE + 2));
    }
}

TEST_CASE("utils-SmallVector-copy-nonassignable", "[utils][SmallVector]")
{
    struct Value
    {
        const int value;
    };
    static_assert(std::is_copy_constructible_v<Value>);
    static_assert(!std::is_copy_assignable_v<Value>);

    for (size_t n : {size_t(0), size_t(2), SMALL_SIZE, SMALL_SIZE + 3}) {
        CAPTURE(n);
        lagrange::SmallVector<Value, SMALL_SIZE> original;
        for (size_t i = 0; i < n; ++i) original.emplace_back(Value{static_cast<int>(i)});

        const auto copied = original;
        REQUIRE(copied.size() == n);
        REQUIRE(copied.data() != original.data());
        REQUIRE(uses_inline_buffer(copied) == (n <= SMALL_SIZE));
        for (size_t i = 0; i < n; ++i) REQUIRE(copied[i].value == static_cast<int>(i));
    }
}

TEST_CASE("utils-SmallVector-allocator-deallocate", "[utils][SmallVector]")
{
    using Allocator = lagrange::SmallBufferAllocator<int, SMALL_SIZE>;
    Allocator allocator;
    Allocator copied(allocator);

    int* inline_data = allocator.allocate(SMALL_SIZE);
    REQUIRE(reinterpret_cast<std::byte*>(inline_data) == allocator.m_small_buffer);
    REQUIRE(allocator.m_small_buffer_used);
    allocator.deallocate(inline_data, SMALL_SIZE);
    REQUIRE_FALSE(allocator.m_small_buffer_used);

    int* borrowed_data = copied.allocate(SMALL_SIZE);
    REQUIRE(borrowed_data == inline_data);
    REQUIRE(allocator.m_small_buffer_used);

    int* heap_data = allocator.allocate(SMALL_SIZE);
    REQUIRE(heap_data != borrowed_data);
    allocator.deallocate(heap_data, SMALL_SIZE);
    REQUIRE(allocator.m_small_buffer_used);

    copied.deallocate(borrowed_data, SMALL_SIZE);
    REQUIRE_FALSE(allocator.m_small_buffer_used);

    int* reused_data = allocator.allocate(SMALL_SIZE);
    REQUIRE(reused_data == inline_data);
    copied.deallocate(reused_data, SMALL_SIZE);
    REQUIRE_FALSE(allocator.m_small_buffer_used);
}

TEST_CASE("utils-SmallVector-benchmark", "[utils][SmallVector][!benchmark]")
{
    using namespace lagrange;

    BENCHMARK_ADVANCED("utils-SmallVector-small-construct")
    (Catch::Benchmark::Chronometer meter)
    {
        std::vector<Catch::Benchmark::storage_for<SmallVector<int, SMALL_SIZE>>> storage(
            meter.runs());
        meter.measure([&](size_t i) { storage[i].construct(); });
    };

    BENCHMARK_ADVANCED("utils-SmallVector-std-construct")
    (Catch::Benchmark::Chronometer meter)
    {
        std::vector<Catch::Benchmark::storage_for<std::vector<int>>> storage(meter.runs());
        meter.measure([&](size_t i) { storage[i].construct(); });
    };

    BENCHMARK("utils-SmallVector-small-push_back-small")
    {
        SmallVector<int, SMALL_SIZE> v;
        for (size_t i = 0; i < SMALL_SIZE; ++i) v.push_back((int)i);
        return v.size();
    };

    BENCHMARK("utils-SmallVector-std-push_back-small")
    {
        std::vector<int> v;
        for (size_t i = 0; i < SMALL_SIZE; ++i) v.push_back((int)i);
        return v.size();
    };

    BENCHMARK("utils-SmallVector-small-push_back-large")
    {
        SmallVector<int, SMALL_SIZE> v;
        for (size_t i = 0; i < LARGE_SIZE; ++i) v.push_back((int)i);
        return v.size();
    };

    BENCHMARK("utils-SmallVector-std-push_back-large")
    {
        std::vector<int> v;
        for (size_t i = 0; i < LARGE_SIZE; ++i) v.push_back((int)i);
        return v.size();
    };

    {
        SmallVector<int, SMALL_SIZE> v;
        v.resize(LARGE_SIZE);
        BENCHMARK("utils-SmallVector-small-clear_and_push_back")
        {
            v.clear();
            for (size_t i = 0; i < LARGE_SIZE; ++i) v.push_back((int)i);
            return v.size();
        };
    }

    {
        std::vector<int> v;
        v.resize(LARGE_SIZE);
        BENCHMARK("utils-SmallVector-std-clear_and_push_back")
        {
            v.clear();
            for (size_t i = 0; i < LARGE_SIZE; ++i) v.push_back((int)i);
            return v.size();
        };
    }
}
