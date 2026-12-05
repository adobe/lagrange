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
#include <lagrange/geodesic/GeodesicEngineDGPC.h>
#include <lagrange/testing/common.h>
#include <lagrange/views.h>

#include <catch2/catch_template_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <array>
#include <cmath>
#include <limits>

namespace {

template <typename Scalar>
void check_vertex_source_limits(
    lagrange::SurfaceMesh<Scalar, uint32_t>& mesh,
    lagrange::geodesic::GeodesicEngineDGPC<Scalar, uint32_t>& engine,
    uint32_t source_facet,
    const std::array<double, 3>& reference)
{
    const auto facet = mesh.get_facet_vertices(source_facet);
    for (size_t seed = 0; seed < 3; ++seed) {
        CAPTURE(source_facet, seed);
        lagrange::geodesic::SingleSourceGeodesicOptions options;
        options.source_facet_id = source_facet;
        options.ref_dir = reference;
        options.second_ref_dir = {2, 1, 0};
        std::array<double, 3> bc = {0, 0, 0};
        bc[seed] = 1;
        options.source_facet_bc = {bc[1], bc[2]};
        auto result = engine.single_source_geodesic(options);
        const auto vertex_angles =
            lagrange::attribute_vector_view<Scalar>(mesh, result.polar_angle_id).eval();
        const auto vertex_distances =
            lagrange::attribute_vector_view<Scalar>(mesh, result.geodesic_distance_id).eval();
        bc.fill(1e-8);
        bc[seed] = 1 - 2e-8;
        options.source_facet_bc = {bc[1], bc[2]};
        result = engine.single_source_geodesic(options);
        const auto near_angles =
            lagrange::attribute_vector_view<Scalar>(mesh, result.polar_angle_id);
        const auto near_distances =
            lagrange::attribute_vector_view<Scalar>(mesh, result.geodesic_distance_id);
        for (size_t corner = 0; corner < 3; ++corner) {
            if (corner == seed) continue;
            const auto v = facet[corner];
            CAPTURE(v);
            const double difference = double(near_angles[v]) - double(vertex_angles[v]);
            const double wrapped = std::atan2(std::sin(difference), std::cos(difference));
            CHECK_THAT(wrapped, Catch::Matchers::WithinAbs(0.0, 1e-6));
            CHECK_THAT(
                double(near_distances[v]),
                Catch::Matchers::WithinAbs(double(vertex_distances[v]), 2e-6));
        }
    }
}

} // namespace

TEMPLATE_TEST_CASE("DGPC mollification of degenerate triangles", "[geodesic][dgpc]", float, double)
{
    using Scalar = TestType;
    using Mesh = lagrange::SurfaceMesh<Scalar, uint32_t>;
    Mesh mesh;
    mesh.add_vertex({0, 0, 0});
    mesh.add_vertex({1, 0, 0});
    mesh.add_vertex({0, 1, 0});
    SECTION("Coincident vertices")
    {
        mesh.add_vertex({0, 1, 0});
    }
    SECTION("Collinear vertices")
    {
        mesh.add_vertex({Scalar(0.5), Scalar(0.5), 0});
    }
    SECTION("Nearly collinear vertices")
    {
        mesh.add_vertex({Scalar(0.5), Scalar(0.5), Scalar(1e-14)});
    }
    mesh.add_triangle(0, 1, 2);
    mesh.add_triangle(1, 3, 2);
    const auto original_vertices = lagrange::vertex_view(mesh).eval();
    const auto original_facets = lagrange::facet_view(mesh).eval();
    auto engine = lagrange::geodesic::make_dgpc_engine(mesh);
    for (size_t source_facet : {0, 1}) {
        for (auto bc : {std::array<double, 2>{0.3, 0.3}, {0, 0}, {0.5, 0.5}}) {
            CAPTURE(source_facet, bc);
            lagrange::geodesic::SingleSourceGeodesicOptions options;
            options.source_facet_id = source_facet;
            options.source_facet_bc = bc;
            auto result = engine.single_source_geodesic(options);
            const auto distances =
                lagrange::attribute_vector_view<Scalar>(mesh, result.geodesic_distance_id);
            const auto angles =
                lagrange::attribute_vector_view<Scalar>(mesh, result.polar_angle_id);
            REQUIRE(distances.allFinite());
            REQUIRE(angles.allFinite());
            REQUIRE(distances.minCoeff() >= 0);
        }
    }
    REQUIRE(lagrange::vertex_view(mesh) == original_vertices);
    REQUIRE(lagrange::facet_view(mesh) == original_facets);
}

TEMPLATE_TEST_CASE("DGPC mollification options", "[geodesic][dgpc]", float, double)
{
    using Scalar = TestType;
    using Mesh = lagrange::SurfaceMesh<Scalar, uint32_t>;
    using Engine = lagrange::geodesic::GeodesicEngineDGPC<Scalar, uint32_t>;
    Mesh mesh;
    mesh.add_vertex({0, 0, 0});
    mesh.add_vertex({4, 0, 0});
    mesh.add_vertex({0, 3, 0});
    mesh.add_triangle(0, 1, 2);
    typename Engine::Options options;
    REQUIRE(options.mollification == 1e-6);
    REQUIRE(options.relative);
    double epsilon = 0;
    SECTION("Default leaves well-shaped triangles unchanged") {}
    SECTION("Disabled")
    {
        options.mollification = std::nullopt;
    }
    SECTION("Absolute")
    {
        options.mollification = 3;
        options.relative = false;
        epsilon = 1;
    }
    SECTION("Relative to mean edge length")
    {
        options.mollification = 3;
        epsilon = 10;
    }
    SECTION("Invalid margin")
    {
        for (double margin :
             {-1.0,
              std::numeric_limits<double>::infinity(),
              std::numeric_limits<double>::quiet_NaN()}) {
            options.mollification = margin;
            LA_REQUIRE_THROWS(Engine(mesh, options));
        }
        return;
    }
    auto engine = lagrange::geodesic::make_dgpc_engine(mesh, options);
    auto result = engine.single_source_geodesic({});
    const auto distances =
        lagrange::attribute_vector_view<Scalar>(mesh, result.geodesic_distance_id);
    REQUIRE(distances[0] == 0);
    REQUIRE_THAT(double(distances[1]), Catch::Matchers::WithinAbs(4 + epsilon, 1e-5));
    REQUIRE_THAT(double(distances[2]), Catch::Matchers::WithinAbs(3 + epsilon, 1e-5));

    lagrange::geodesic::SingleSourceGeodesicOptions source;
    source.source_facet_bc = {0.3, 0.3};
    result = engine.single_source_geodesic(source);
    const auto interior_distances =
        lagrange::attribute_vector_view<Scalar>(mesh, result.geodesic_distance_id);
    const double a = 4 + epsilon, b = 3 + epsilon, c = 5 + epsilon;
    const double x = (a * a + b * b - c * c) / (2 * a);
    const double y = std::sqrt(b * b - x * x);
    const double expected = std::hypot(0.3 * (a + x), 0.3 * y);
    REQUIRE_THAT(double(interior_distances[0]), Catch::Matchers::WithinAbs(expected, 1e-5));
}

TEST_CASE("DGPC fully collapsed source with absolute mollification", "[geodesic][dgpc]")
{
    using Engine = lagrange::geodesic::GeodesicEngineDGPC<double, uint32_t>;
    lagrange::SurfaceMesh<double, uint32_t> mesh;
    for (int i = 0; i < 3; ++i) mesh.add_vertex({0, 0, 0});
    mesh.add_triangle(0, 1, 2);
    LA_REQUIRE_THROWS(Engine(mesh));
    Engine::Options options;
    options.mollification = 1e-3;
    options.relative = false;
    auto engine = lagrange::geodesic::make_dgpc_engine(mesh, options);
    for (auto bc : {std::array<double, 2>{0.3, 0.3}, {0, 0}}) {
        lagrange::geodesic::SingleSourceGeodesicOptions source;
        source.source_facet_bc = bc;
        auto result = engine.single_source_geodesic(source);
        REQUIRE(
            lagrange::attribute_vector_view<double>(mesh, result.geodesic_distance_id).allFinite());
        const auto angles = lagrange::attribute_vector_view<double>(mesh, result.polar_angle_id);
        REQUIRE(angles.allFinite());
        REQUIRE(angles.maxCoeff() > angles.minCoeff());
    }
}

TEMPLATE_TEST_CASE(
    "DGPC vertex-source angles agree with interior limits",
    "[geodesic][dgpc]",
    float,
    double)
{
    using Scalar = TestType;
    using Engine = lagrange::geodesic::GeodesicEngineDGPC<Scalar, uint32_t>;
    for (int geometry = 0; geometry < 3; ++geometry) {
        for (int mode = 0; mode < 3; ++mode) {
            if (geometry == 2 && mode != 1) continue;
            lagrange::SurfaceMesh<Scalar, uint32_t> mesh;
            if (geometry == 0) {
                mesh.add_vertex({0, 0, 0});
                mesh.add_vertex({4, 0, 0});
                mesh.add_vertex({0, 3, 0});
            } else if (geometry == 1) {
                mesh.add_vertex({5, -2, 7});
                mesh.add_vertex({5, 2, 7});
                mesh.add_vertex({5, -2, 10});
            } else {
                for (int i = 0; i < 3; ++i) mesh.add_vertex({0, 0, 0});
            }
            mesh.add_triangle(0, 1, 2);
            typename Engine::Options engine_options;
            engine_options.mollification = 3;
            engine_options.relative = mode == 2;
            if (mode == 0) engine_options.mollification = std::nullopt;
            Engine engine(mesh, engine_options);
            for (auto reference : {std::array<double, 3>{0, 1, 0}, {1, 2, 3}, {0, 0, 1}}) {
                CAPTURE(geometry, mode, reference);
                check_vertex_source_limits(mesh, engine, 0, reference);
            }
        }
    }
}

TEMPLATE_TEST_CASE(
    "DGPC seed frames on multi-facet boundary fans",
    "[geodesic][dgpc]",
    float,
    double)
{
    using Scalar = TestType;
    using Engine = lagrange::geodesic::GeodesicEngineDGPC<Scalar, uint32_t>;
    for (bool degenerate_source : {false, true}) {
        for (bool mollification : {false, true}) {
            if (degenerate_source && !mollification) continue;
            lagrange::SurfaceMesh<Scalar, uint32_t> mesh;
            if (degenerate_source) {
                mesh.add_vertex({0, 0, 0});
                mesh.add_vertex({1, 0, 0});
                mesh.add_vertex({0, 1, 0});
                mesh.add_vertex({Scalar(0.5), Scalar(0.5), 0});
                mesh.add_triangle(0, 1, 2);
                mesh.add_triangle(1, 3, 2);
            } else {
                mesh.add_vertex({1, 0, 0});
                mesh.add_vertex({1, 1, 0});
                mesh.add_vertex({0, 1, 0});
                mesh.add_vertex({-1, 1, 0});
                mesh.add_vertex({-1, 0, 0});
                mesh.add_vertex({-1, -1, 0});
                mesh.add_vertex({0, 0, 0});
                for (uint32_t f = 0; f < 5; ++f) mesh.add_triangle(6, f, f + 1);
            }
            typename Engine::Options engine_options;
            engine_options.mollification = 3;
            engine_options.relative = false;
            if (!mollification) engine_options.mollification = std::nullopt;
            Engine engine(mesh, engine_options);
            for (auto reference :
                 {std::array<double, 3>{0, 1, 0}, {1, 1, 0}, {-1, -1, 0}, {0, 0, 1}}) {
                for (uint32_t f = 0; f < mesh.get_num_facets(); ++f) {
                    CAPTURE(degenerate_source, mollification, reference);
                    check_vertex_source_limits(mesh, engine, f, reference);
                }
            }
        }
    }
}

TEMPLATE_TEST_CASE(
    "DGPC boundary one-ring preserves its opening angle",
    "[geodesic][dgpc]",
    float,
    double)
{
    using Scalar = TestType;
    using Engine = lagrange::geodesic::GeodesicEngineDGPC<Scalar, uint32_t>;
    lagrange::SurfaceMesh<Scalar, uint32_t> mesh;
    mesh.add_vertex({0, 0, 0});
    mesh.add_vertex({4, 0, 0});
    mesh.add_vertex({0, 3, 0});
    mesh.add_triangle(0, 1, 2);
    typename Engine::Options engine_options;
    engine_options.mollification = std::nullopt;
    Engine engine(mesh, engine_options);
    lagrange::geodesic::SingleSourceGeodesicOptions options;
    options.source_facet_bc = {0, 1};
    auto result = engine.single_source_geodesic(options);
    const auto angles = lagrange::attribute_vector_view<Scalar>(mesh, result.polar_angle_id);
    const double difference = double(angles[1]) - double(angles[0]);
    REQUIRE_THAT(
        std::atan2(std::sin(difference), std::cos(difference)),
        Catch::Matchers::WithinAbs(std::atan2(4.0, 3.0), 1e-6));
}

TEMPLATE_TEST_CASE(
    "DGPC over-wound boundary fans wrap polar angles",
    "[geodesic][dgpc]",
    float,
    double)
{
    using Scalar = TestType;
    using Engine = lagrange::geodesic::GeodesicEngineDGPC<Scalar, uint32_t>;
    const double pi = std::acos(-1.0);
    const std::array<std::array<Scalar, 3>, 3> axes = {{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    lagrange::SurfaceMesh<Scalar, uint32_t> mesh;
    mesh.add_vertex({0, 0, 0});
    // Distinct vertices repeat orthogonal rays, giving an open fan with six pi of corner angle.
    for (uint32_t v = 0; v <= 12; ++v) mesh.add_vertex(axes[v % 3]);
    for (uint32_t f = 0; f < 12; ++f) mesh.add_triangle(0, f + 1, f + 2);
    for (bool mollification : {false, true}) {
        typename Engine::Options engine_options;
        engine_options.mollification = 3;
        engine_options.relative = false;
        if (!mollification) engine_options.mollification = std::nullopt;
        Engine engine(mesh, engine_options);
        const double epsilon = mollification ? 3 - (2 - std::sqrt(2.0)) : 0;
        const double side = 1 + epsilon;
        const double opposite = std::sqrt(2.0) + epsilon;
        const double corner_angle = std::acos(1 - opposite * opposite / (2 * side * side));
        for (uint32_t source_facet : {0, 1, 5, 9, 11}) {
            for (double phase : {0.0, -0.75 * pi, 0.75 * pi}) {
                CAPTURE(mollification, source_facet, phase);
                lagrange::geodesic::SingleSourceGeodesicOptions options;
                options.source_facet_id = source_facet;
                const auto& axis = axes[source_facet % 3];
                const auto& transverse = axes[(source_facet + 1) % 3];
                for (size_t d = 0; d < 3; ++d) {
                    options.ref_dir[d] =
                        std::cos(phase) * axis[d] + std::sin(phase) * transverse[d];
                }
                const auto result = engine.single_source_geodesic(options);
                const auto angles =
                    lagrange::attribute_vector_view<Scalar>(mesh, result.polar_angle_id);
                const auto distances =
                    lagrange::attribute_vector_view<Scalar>(mesh, result.geodesic_distance_id);
                REQUIRE(angles.allFinite());
                REQUIRE(distances.allFinite());
                for (uint32_t v = 0; v <= 12; ++v) {
                    CAPTURE(v);
                    CHECK(std::abs(angles[v + 1]) <= Scalar(pi));
                    const double expected = -phase + (double(v) - source_facet) * corner_angle;
                    const double difference = double(angles[v + 1]) - expected;
                    CHECK_THAT(
                        std::atan2(std::sin(difference), std::cos(difference)),
                        Catch::Matchers::WithinAbs(0.0, 1e-6));
                    CHECK_THAT(double(distances[v + 1]), Catch::Matchers::WithinAbs(side, 1e-6));
                }
            }
        }
    }
}

TEMPLATE_TEST_CASE("DGPC closed one-ring angular normalization", "[geodesic][dgpc]", float, double)
{
    using Scalar = TestType;
    using Engine = lagrange::geodesic::GeodesicEngineDGPC<Scalar, uint32_t>;
    lagrange::SurfaceMesh<Scalar, uint32_t> mesh;
    mesh.add_vertex({0, 0, 0});
    mesh.add_vertex({1, 0, 0});
    mesh.add_vertex({0, 1, 0});
    mesh.add_vertex({0, 0, 1});
    mesh.add_triangle(0, 1, 2);
    mesh.add_triangle(0, 2, 3);
    mesh.add_triangle(0, 3, 1);
    for (bool mollification : {false, true}) {
        typename Engine::Options engine_options;
        engine_options.mollification = 3;
        engine_options.relative = false;
        if (!mollification) engine_options.mollification = std::nullopt;
        Engine engine(mesh, engine_options);
        auto result = engine.single_source_geodesic({});
        const auto angles = lagrange::attribute_vector_view<Scalar>(mesh, result.polar_angle_id);
        for (size_t v = 1; v <= 3; ++v) {
            const double difference = double(angles[v == 3 ? 1 : v + 1]) - double(angles[v]);
            REQUIRE_THAT(
                std::atan2(std::sin(difference), std::cos(difference)),
                Catch::Matchers::WithinAbs(2 * std::acos(-1.0) / 3, 1e-6));
        }
    }
}

TEST_CASE("DGPC mollification respects the propagation radius", "[geodesic][dgpc]")
{
    lagrange::SurfaceMesh<double, uint32_t> mesh;
    mesh.add_vertex({0, 0, 0});
    mesh.add_vertex({1, 0, 0});
    mesh.add_vertex({0, 1, 0});
    mesh.add_vertex({0, 1, 0});
    mesh.add_triangle(0, 1, 2);
    mesh.add_triangle(1, 3, 2);
    lagrange::geodesic::SingleSourceGeodesicOptions options;
    options.source_facet_bc = {0.3, 0.3};
    options.radius = 0.01;
    auto result = lagrange::geodesic::make_dgpc_engine(mesh).single_source_geodesic(options);
    const auto distances =
        lagrange::attribute_vector_view<double>(mesh, result.geodesic_distance_id);
    REQUIRE(distances[3] == -1);
}
