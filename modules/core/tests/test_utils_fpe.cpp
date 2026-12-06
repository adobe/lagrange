/*
 * Copyright 2026 Adobe. All rights reserved.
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

#include <lagrange/utils/build.h>
#include <lagrange/utils/fpe.h>

#include <stdexcept>

#if LAGRANGE_TARGET_OS(LINUX)
    #include <fenv.h>

    #include <atomic>

// clang-format off
#include <lagrange/utils/warnoff.h>
#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>
#include <lagrange/utils/warnon.h>
// clang-format on

namespace {

// Returns true if every thread running this parallel loop has the given exception traps enabled.
bool all_threads_have_traps(int expected)
{
    std::atomic<bool> same{true};
    tbb::parallel_for(tbb::blocked_range<int>(0, 1024, 1), [&](const tbb::blocked_range<int>&) {
        if (fegetexcept() != expected) same = false;
    });
    return same;
}

} // namespace
#endif

TEST_CASE("with_fpe", "[core][utils][fpe]")
{
    SECTION("runs the function")
    {
        bool called = false;
        lagrange::with_fpe([&] { called = true; });
        REQUIRE(called);
    }

    SECTION("propagates exceptions")
    {
        REQUIRE_THROWS_AS(
            lagrange::with_fpe([] { throw std::runtime_error("expected"); }),
            std::runtime_error);
    }

#if LAGRANGE_TARGET_OS(LINUX)
    SECTION("scopes the traps to the function, including TBB workers")
    {
        const int before = fegetexcept();
        int inside = before;
        bool workers_match = false;
        lagrange::with_fpe([&] {
            inside = fegetexcept();
            workers_match = all_threads_have_traps(inside);
        });
        REQUIRE(workers_match);
        REQUIRE(fegetexcept() == before);
        REQUIRE(all_threads_have_traps(before));
    }

    SECTION("restores the traps after an exception")
    {
        const int before = fegetexcept();
        REQUIRE_THROWS(lagrange::with_fpe([] { throw std::runtime_error("expected"); }));
        REQUIRE(fegetexcept() == before);
        REQUIRE(all_threads_have_traps(before));
    }
#endif
}
