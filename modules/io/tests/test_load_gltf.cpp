/*
 * Copyright 2023 Adobe. All rights reserved.
 * This file is licensed to you under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License. You may obtain a copy
 * of the License at http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software distributed under
 * the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR REPRESENTATIONS
 * OF ANY KIND, either express or implied. See the License for the specific language
 * governing permissions and limitations under the License.
 */
#include <lagrange/Logger.h>
#include <lagrange/attribute_names.h>
#include <lagrange/io/load_mesh_gltf.h>
#include <lagrange/io/load_simple_scene_gltf.h>
#include <lagrange/io/save_simple_scene_gltf.h>
#include <lagrange/mesh_cleanup/remove_topologically_degenerate_facets.h>
#include <lagrange/scene/simple_scene_convert.h>
#include <lagrange/testing/common.h>

#include <catch2/matchers/catch_matchers_string.hpp>

#include <fstream>
#include <sstream>

using namespace lagrange;

namespace {

// Positions (0, 1, 2) and indices (0, 1, 2) of a single triangle, as little-endian bytes.
constexpr std::string_view triangle_base64 =
    "AACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAAAAAAAAAAAAIA/AAAAAAEAAAACAAAA";

// A glTF triangle whose 48-byte buffer has the given extra properties.
std::string gltf_triangle(std::string_view buffer, std::string_view primitive = R"(,"indices":1)")
{
    return std::string(R"({"asset":{"version":"2.0"},"buffers":[{"byteLength":48)") +
           std::string(buffer) +
           R"(}],"bufferViews":[{"buffer":0,"byteLength":36},
           {"buffer":0,"byteOffset":36,"byteLength":12}],
           "accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"},
           {"bufferView":1,"componentType":5125,"count":3,"type":"SCALAR"}],
           "meshes":[{"primitives":[{"attributes":{"POSITION":0})" +
           std::string(primitive) + R"(}]}],"nodes":[{"mesh":0}],"scenes":[{"nodes":[0]}]})";
}

std::string data_uri(std::string_view base64)
{
    return R"(,"uri":"data:application/octet-stream;base64,)" + std::string(base64) + "\"";
}

SurfaceMesh32f load_gltf_string(const std::string& gltf)
{
    std::stringstream stream(gltf);
    return io::load_mesh_gltf<SurfaceMesh32f>(stream);
}

} // namespace

// this file is a single gltf with embedded buffers
TEST_CASE("load_mesh_gltf", "[io]")
{
    SECTION("stitched")
    {
        lagrange::io::LoadOptions options;
        options.stitch_vertices = true;
        auto mesh = io::load_mesh_gltf<lagrange::SurfaceMesh32f>(
            testing::get_data_path("open/io/three_cubes_instances.gltf"),
            options);
        REQUIRE(mesh.get_num_vertices() == 3 * 8);
        REQUIRE(mesh.get_num_facets() == 3 * 12);
        REQUIRE(mesh.has_attribute(AttributeName::normal));
        REQUIRE(mesh.has_attribute(std::string(AttributeName::texcoord) + "_0"));
    }

    SECTION("unstitched")
    {
        lagrange::io::LoadOptions options;
        options.stitch_vertices = false;
        auto mesh = io::load_mesh_gltf<lagrange::SurfaceMesh32f>(
            testing::get_data_path("open/io/three_cubes_instances.gltf"),
            options);
        REQUIRE(mesh.get_num_vertices() == 3 * 24);
        REQUIRE(mesh.get_num_facets() == 3 * 12);
        REQUIRE(mesh.has_attribute(AttributeName::normal));
        REQUIRE(mesh.has_attribute(std::string(AttributeName::texcoord) + "_0"));
    }
}

TEST_CASE("load_simple_scene_gltf", "[io]")
{
    auto scene = lagrange::io::load_simple_scene_gltf<lagrange::scene::SimpleScene32f3>(
        lagrange::testing::get_data_path("open/io/three_cubes_instances.gltf"));
    REQUIRE(scene.get_num_meshes() == 1);
    REQUIRE(scene.get_num_instances(0) == 3);

    const auto& t1 = scene.get_instance(0, 0).transform;
    const auto& t2 = scene.get_instance(0, 1).transform;
    const auto& t3 = scene.get_instance(0, 2).transform;
    REQUIRE(!t1.isApprox(t2));
    REQUIRE(!t2.isApprox(t3));
    REQUIRE(!t3.isApprox(t1));
}

// this file is a gltf with separate .bin and textures
TEST_CASE("load_mesh_gltf_animated_cube", "[io]")
{
    auto mesh = io::load_mesh_gltf<lagrange::SurfaceMesh32f>(
        testing::get_data_path("open/io/gltf_animated_cube/AnimatedCube.gltf"));
    REQUIRE(mesh.get_num_vertices() == 36);
    REQUIRE(mesh.get_num_facets() == 12);
    REQUIRE(mesh.has_attribute(AttributeName::normal));
    REQUIRE(mesh.has_attribute(std::string(AttributeName::texcoord) + "_0"));
}

// this file contains a single mesh with two separate components.
TEST_CASE("load_gltf_avocado", "[io]")
{
    auto mesh = io::load_mesh_gltf<lagrange::SurfaceMesh32f>(
        testing::get_data_path("open/io/avocado/Avocado.gltf"));
    REQUIRE(mesh.get_num_vertices() > 0);
    REQUIRE(mesh.get_num_facets() > 0);
    REQUIRE(mesh.has_attribute(AttributeName::normal));
    REQUIRE(mesh.has_attribute(std::string(AttributeName::texcoord) + "_0"));

    auto scene = io::load_simple_scene_gltf<lagrange::scene::SimpleScene32f3>(
        testing::get_data_path("open/io/avocado/Avocado.gltf"));
    REQUIRE(scene.get_num_meshes() == 1);
    REQUIRE(scene.get_num_instances(0) == 1);
}

// this file contains a single mesh with two texcoords.
TEST_CASE("load_gltf_multi_uv", "[io]")
{
    auto mesh = io::load_mesh_gltf<lagrange::SurfaceMesh32f>(
        testing::get_data_path("open/io/MultiUVTest.glb"));
    REQUIRE(mesh.get_num_vertices() > 0);
    REQUIRE(mesh.get_num_facets() > 0);
    REQUIRE(mesh.has_attribute(AttributeName::normal));
    REQUIRE(mesh.has_attribute(std::string(AttributeName::texcoord) + "_0"));
    REQUIRE(mesh.has_attribute(std::string(AttributeName::texcoord) + "_1"));

    auto scene = io::load_simple_scene_gltf<lagrange::scene::SimpleScene32f3>(
        testing::get_data_path("open/io/MultiUVTest.glb"));
    REQUIRE(scene.get_num_meshes() == 1);
    REQUIRE(scene.get_num_instances(0) == 1);
}

// This file contains a model made of many different meshes (29!)
// There are no textures and no UVs, each component has a material with a different base color.
// There are a number of topologically degenerate facets, which are removed by Blender if you try to
// use it to export the scene to .obj.
TEST_CASE("load_gltf_engine", "[io]")
{
    // Load as single mesh
    auto mesh = io::load_mesh_gltf<lagrange::SurfaceMesh32f>(
        testing::get_data_path("open/io/gltf_engine/2CylinderEngine.gltf"));
    REQUIRE(mesh.get_num_vertices() == 84657);
    REQUIRE(mesh.get_num_facets() == 121496);
    REQUIRE(mesh.has_attribute(AttributeName::normal));

    // Load as simple scene
    using Index = uint32_t;
    auto scene = io::load_simple_scene_gltf<lagrange::scene::SimpleScene32f3>(
        testing::get_data_path("open/io/gltf_engine/2CylinderEngine.gltf"));
    Index num_facets = 0;
    for (Index i = 0; i < scene.get_num_meshes(); i++) {
        lagrange::remove_topologically_degenerate_facets(scene.ref_mesh(i));
        num_facets += scene.get_mesh(i).get_num_facets() * scene.get_num_instances(i);
    }
    REQUIRE(num_facets == 110342); // Matches the #facets on a .obj exported from Blender
}

TEST_CASE("load_glb_triangle", "[io]")
{
    auto mesh = io::load_mesh_gltf<lagrange::SurfaceMesh32f>(
        testing::get_data_path("open/io/triangle.glb"));
    REQUIRE(mesh.get_num_vertices() == 3);
    REQUIRE(mesh.get_num_facets() == 1);
}

TEST_CASE("load_gltf_point_cloud", "[io][gltf]")
{
    using Scalar = double;
    using Index = uint32_t;

    lagrange::SurfaceMesh<Scalar, Index> mesh;
    mesh.add_vertex({0, 0, 0});
    Scalar normal_data[] = {0, 0, 1};
    mesh.create_attribute<Scalar>(
        AttributeName::normal,
        AttributeElement::Vertex,
        AttributeUsage::Normal,
        3,
        {normal_data, 3});

    std::stringstream ss;
    auto scene = lagrange::scene::mesh_to_simple_scene(mesh);
    REQUIRE(scene.get_num_meshes() == 1);
    lagrange::io::save_simple_scene_gltf(ss, scene);

    lagrange::io::LoadOptions options;
    options.stitch_vertices = true;
    auto scene2 = lagrange::io::load_simple_scene_gltf<lagrange::scene::SimpleScene<Scalar, Index>>(
        ss,
        options);
    REQUIRE(scene2.get_num_meshes() == 1);
    REQUIRE(scene2.get_mesh(0).get_num_vertices() == 1);
    REQUIRE(scene2.get_mesh(0).get_num_facets() == 0);
    REQUIRE(scene2.get_mesh(0).has_attribute(AttributeName::normal));
}

TEST_CASE("load_gltf_non_triangle_simple", "[io][gltf]" LA_CORP_FLAG)
{
    io::LoadOptions options;
    options.quiet = true;
    auto scene = io::load_simple_scene_gltf<lagrange::scene::SimpleScene32f3>(
        testing::get_data_path("corp/io/segments.glb"),
        options);
    REQUIRE(scene.get_num_meshes() == 2);
    REQUIRE(scene.get_mesh(0).get_num_vertices() == 0);
    REQUIRE(scene.get_mesh(0).get_num_facets() == 0);
    REQUIRE(scene.get_mesh(1).get_num_vertices() == 198);
    REQUIRE(scene.get_mesh(1).get_num_facets() == 130);
}

TEST_CASE("load_gltf buffers", "[io][gltf]")
{
    SECTION("embedded")
    {
        const auto mesh = load_gltf_string(gltf_triangle(data_uri(triangle_base64)));
        REQUIRE(mesh.get_num_vertices() == 3);
        REQUIRE(mesh.get_num_facets() == 1);
    }

    SECTION("non-indexed primitive")
    {
        const auto mesh = load_gltf_string(gltf_triangle(data_uri(triangle_base64), ""));
        REQUIRE(mesh.get_num_vertices() == 3);
        REQUIRE(mesh.get_num_facets() == 1);
    }

    SECTION("missing data")
    {
        const std::string missing = "glTF buffer 0 is missing data";
        LA_REQUIRE_THROWS_WITH(load_gltf_string(gltf_triangle("")), missing);
        LA_REQUIRE_THROWS_WITH(load_gltf_string(gltf_triangle(data_uri("!!!!"))), missing);
    }

    SECTION("partial triangle")
    {
        auto gltf = gltf_triangle(data_uri(triangle_base64));
        const std::string count = R"("count":3,"type":"SCALAR")";
        gltf.replace(gltf.find(count), count.size(), R"("count":2,"type":"SCALAR")");
        LA_REQUIRE_THROWS_WITH(
            load_gltf_string(gltf),
            "glTF triangle primitive has a partial triangle");
    }

    SECTION("accessor without buffer view")
    {
        auto gltf = gltf_triangle(data_uri(triangle_base64));
        const std::string view = R"("bufferView":0,)";
        gltf.erase(gltf.find(view), view.size());
        LA_REQUIRE_THROWS_WITH(
            load_gltf_string(gltf),
            "glTF accessors without a buffer view are not supported");
    }

    SECTION("external file")
    {
        const auto path = testing::get_test_output_path("test_load_gltf/buffers/triangle.gltf");
        const float positions[] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
        const uint32_t indices[] = {0, 1, 2};
        std::ofstream bin(path.parent_path() / "triangle data.bin", std::ios::binary);
        bin.write(reinterpret_cast<const char*>(positions), sizeof(positions));
        bin.write(reinterpret_cast<const char*>(indices), sizeof(indices));
        bin.close();

        std::ofstream(path) << gltf_triangle(R"(,"uri":"triangle%20data.bin")");
        REQUIRE(io::load_mesh_gltf<SurfaceMesh32f>(path).get_num_facets() == 1);

        fs::create_directories(path.parent_path() / "sub");
        std::ofstream(path) << gltf_triangle(R"(,"uri":"sub%2F..%2Ftriangle%20data.bin")");
        REQUIRE(io::load_mesh_gltf<SurfaceMesh32f>(path).get_num_facets() == 1);

        std::ofstream(path) << gltf_triangle(R"(,"uri":"..%2Fbuffers%2Ftriangle%20data.bin")");
        LA_REQUIRE_THROWS_WITH(
            io::load_mesh_gltf<SurfaceMesh32f>(path),
            "glTF URIs cannot leave their directory: ..%2Fbuffers%2Ftriangle%20data.bin");
    }
}

TEST_CASE("load_gltf large embedded buffer", "[io][gltf]" LA_SLOW_DEBUG_FLAG)
{
    // The base64 data URI is longer than TinyGLTF's default 64 MiB JSON string limit.
    const size_t num_bytes = 3 * ((size_t(1) << 24) + 1);
    std::string gltf = R"({"asset":{"version":"2.0"},"buffers":[{"byteLength":)" +
                       std::to_string(num_bytes) +
                       R"(,"uri":"data:application/octet-stream;base64,)";
    gltf.append(num_bytes / 3 * 4, 'A');
    gltf += R"("}]})";
    std::stringstream stream(std::move(gltf));
    const auto scene = io::load_simple_scene_gltf<scene::SimpleScene32f3>(stream);
    REQUIRE(scene.get_num_meshes() == 0);
}
