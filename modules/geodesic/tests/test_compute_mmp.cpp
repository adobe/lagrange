/*
 * Copyright 2025 Adobe. All rights reserved.
 * This file is licensed to you under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License. You may obtain a copy
 * of the License at http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software distributed under
 * the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR REPRESENTATIONS
 * OF ANY KIND, either express or implied. See the License for the specific language
 * governing permissions and limitations under the License.
 */
#include <lagrange/geodesic/GeodesicEngineMMP.h>
#include <lagrange/testing/common.h>
#include <lagrange/utils/invalid.h>
#include <lagrange/views.h>

#include <catch2/matchers/catch_matchers_floating_point.hpp>

TEST_CASE("geodesic mmp", "[geodesic][mmp]")
{
    using Scalar = float;
    using Index = uint32_t;

    auto mesh = lagrange::testing::load_surface_mesh<Scalar, Index>("open/core/ball.obj");

    // Compute geodesic distance using MMP
    auto geodesic_dist_id =
        lagrange::geodesic::make_mmp_engine(mesh).single_source_geodesic({}).geodesic_distance_id;

    auto geodesic_distance = lagrange::attribute_vector_view<Scalar>(mesh, geodesic_dist_id);

    REQUIRE_THAT(geodesic_distance.maxCoeff(), Catch::Matchers::WithinRel(M_PI * 10, 0.01));
}

TEST_CASE("geodesic mmp multi-source", "[geodesic][mmp]")
{
    using Scalar = double;
    using Index = uint32_t;

    auto mesh = lagrange::testing::load_surface_mesh<Scalar, Index>("open/core/ball.obj");
    auto engine = lagrange::geodesic::make_mmp_engine(mesh);

    const std::vector<Index> sources = {0, mesh.get_num_vertices() / 2};

    SECTION("min of single-source distances")
    {
        std::vector<Eigen::VectorXd> single(sources.size());
        for (size_t i = 0; i < sources.size(); ++i) {
            const std::vector<Index> s = {sources[i]};
            lagrange::geodesic::MultiSourceGeodesicOptions opt;
            opt.output_geodesic_attribute_name = "single";
            auto id = engine.multi_source_geodesic(s, opt).geodesic_distance_id;
            single[i] = lagrange::attribute_vector_view<Scalar>(mesh, id);
        }

        auto id = engine.multi_source_geodesic(sources).geodesic_distance_id;
        auto dist = lagrange::attribute_vector_view<Scalar>(mesh, id);
        for (Index s : sources) {
            REQUIRE(dist[s] == 0);
        }
        const Eigen::VectorXd expected = single[0].cwiseMin(single[1]);
        REQUIRE(dist.isApprox(expected, 1e-8));
    }

    SECTION("radius")
    {
        lagrange::geodesic::MultiSourceGeodesicOptions opt;
        opt.radius = 1.0;
        auto id = engine.multi_source_geodesic(sources, opt).geodesic_distance_id;
        auto dist = lagrange::attribute_vector_view<Scalar>(mesh, id);
        Index num_invalid = 0;
        for (Index v = 0; v < mesh.get_num_vertices(); ++v) {
            if (dist[v] == lagrange::invalid<Scalar>()) {
                ++num_invalid;
            } else {
                REQUIRE(dist[v] <= opt.radius);
            }
        }
        REQUIRE(num_invalid > 0);
    }
}
