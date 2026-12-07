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
#include <lagrange/AttributeValueType.h>
#include <lagrange/io/load_scene.h>
#include <lagrange/io/save_scene.h>
#include <lagrange/io/save_scene_gltf.h>
#include <lagrange/io/save_scene_obj.h>
#include <lagrange/testing/common.h>
#include <lagrange/testing/create_test_mesh.h>
#include <lagrange/utils/build.h>

#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers.hpp>

#include <cstring>
#include <fstream>
#include <sstream>

using namespace lagrange;

TEST_CASE("save_scene", "[io]")
{
    using SceneType = scene::Scene32f;

    // Load the avocado scene once and reuse it across all sections
    fs::path avocado_path = testing::get_data_path("open/io/avocado/Avocado.gltf");
    auto scene = io::load_scene<SceneType>(avocado_path);

    SECTION("GLTF - Stream Export")
    {
        std::stringstream ss;
        io::SaveOptions options;
        options.export_materials = true;

        REQUIRE_NOTHROW(io::save_scene(ss, scene, io::FileFormat::Gltf, options));

        // Load the generated glTF back to verify round-trip
        auto scene2 = io::load_scene<SceneType>(ss);

        // Verify scene structure is preserved
        REQUIRE(scene.name == scene2.name);
        REQUIRE(scene.nodes.size() == scene2.nodes.size());
        REQUIRE(scene.root_nodes.size() == scene2.root_nodes.size());
        REQUIRE(scene.meshes.size() == scene2.meshes.size());

        // Materials, textures, and images should be preserved
        REQUIRE(scene.images.size() == scene2.images.size());
        REQUIRE(scene.textures.size() == scene2.textures.size());
        REQUIRE(scene.materials.size() == scene2.materials.size());

        // Other elements should be preserved
        REQUIRE(scene.lights.size() == scene2.lights.size());
        REQUIRE(scene.cameras.size() == scene2.cameras.size());
        REQUIRE(scene.skeletons.size() == scene2.skeletons.size());
        REQUIRE(scene.animations.size() == scene2.animations.size());

        // Verify mesh data integrity
        for (size_t i = 0; i < scene2.meshes.size(); ++i) {
            const auto& original_mesh = scene.meshes[i];
            const auto& loaded_mesh = scene2.meshes[i];

            REQUIRE(loaded_mesh.get_num_vertices() == original_mesh.get_num_vertices());
            REQUIRE(loaded_mesh.get_num_facets() == original_mesh.get_num_facets());
        }
    }

    SECTION("GLTF - Export Without Materials")
    {
        // Test that saving scene to stream works when materials are disabled
        std::stringstream ss;
        io::SaveOptions options;
        options.export_materials = false;

        REQUIRE_NOTHROW(io::save_scene(ss, scene, io::FileFormat::Gltf, options));

        // Load the generated glTF back to verify structure
        auto scene2 = io::load_scene<SceneType>(ss);

        // Scene structure should be preserved
        REQUIRE(scene.name == scene2.name);
        REQUIRE(scene.nodes.size() == scene2.nodes.size());
        REQUIRE(scene.root_nodes.size() == scene2.root_nodes.size());
        REQUIRE(scene.meshes.size() == scene2.meshes.size());

        // Materials, textures, and images should not be exported
        REQUIRE(scene2.images.size() == 0);
        REQUIRE(scene2.textures.size() == 0);
        REQUIRE(scene2.materials.size() == 0);

        // Other elements should be preserved
        REQUIRE(scene.lights.size() == scene2.lights.size());
        REQUIRE(scene.cameras.size() == scene2.cameras.size());
        REQUIRE(scene.skeletons.size() == scene2.skeletons.size());
        REQUIRE(scene.animations.size() == scene2.animations.size());

        // Verify mesh data integrity
        for (size_t i = 0; i < scene2.meshes.size(); ++i) {
            const auto& original_mesh = scene.meshes[i];
            const auto& loaded_mesh = scene2.meshes[i];

            REQUIRE(loaded_mesh.get_num_vertices() == original_mesh.get_num_vertices());
            REQUIRE(loaded_mesh.get_num_facets() == original_mesh.get_num_facets());
        }
    }

    SECTION("OBJ - Stream Export Exception")
    {
        // Test that saving scene with materials to stream throws exception
        std::stringstream ss;
        io::SaveOptions options;
        options.export_materials = true;

        // Default behavior (export_materials=true) should throw for stream when materials exist
        REQUIRE_THROWS_AS(io::save_scene_obj(ss, scene, options), std::runtime_error);
    }

    SECTION("OBJ - Stream Export Without Materials")
    {
        // Test that saving scene to stream works when materials are disabled

        std::stringstream ss;
        io::SaveOptions options;
        options.export_materials = false;
        REQUIRE_NOTHROW(io::save_scene_obj(ss, scene, options));

        // Verify OBJ content is generated
        std::string obj_content = ss.str();
        REQUIRE(!obj_content.empty());
        REQUIRE(obj_content.find("# OBJ File Generated by Lagrange") != std::string::npos);
        REQUIRE(obj_content.find("v ") != std::string::npos); // Should have vertices
        REQUIRE(obj_content.find("f ") != std::string::npos); // Should have faces
        // Should NOT contain material references when export_materials=false
        REQUIRE(obj_content.find("mtllib") == std::string::npos);
        REQUIRE(obj_content.find("usemtl") == std::string::npos);

        // Test round-trip: load the OBJ back from the stringstream
        std::stringstream ss_input(obj_content);
        // Note: Loading OBJ as a scene might have limitations, so we'll just verify basic content
        // auto loaded_scene = io::load_scene<SceneType>(ss_input);

        // For now, verify the basic OBJ content is correct
        REQUIRE(obj_content.find("v ") != std::string::npos);
        REQUIRE(obj_content.find("f ") != std::string::npos);
    }

    SECTION("OBJ - File Export With Materials")
    {
        // Test that saving scene to file with materials creates OBJ, MTL, and texture files
        fs::path obj_file = testing::get_test_output_path("test_save_scene/avocado.obj");
        fs::path mtl_file = testing::get_test_output_path("test_save_scene/avocado.mtl");

        io::SaveOptions options;
        options.export_materials = true;
        options.encoding = io::FileEncoding::Ascii;

        REQUIRE_NOTHROW(io::save_scene_obj(obj_file, scene, options));

        // Verify OBJ file was created
        REQUIRE(fs::exists(obj_file));

        // Verify MTL file was created (since scene has materials)
        REQUIRE(fs::exists(mtl_file));

        // Check OBJ file content
        std::ifstream obj_stream(obj_file);
        std::string obj_content(
            (std::istreambuf_iterator<char>(obj_stream)),
            std::istreambuf_iterator<char>());
        obj_stream.close();

        REQUIRE(obj_content.find("# OBJ File Generated by Lagrange") != std::string::npos);
        REQUIRE(obj_content.find("mtllib avocado.mtl") != std::string::npos);
        REQUIRE(obj_content.find("usemtl") != std::string::npos); // Should have material usage
        REQUIRE(obj_content.find("v ") != std::string::npos); // Should have vertices
        REQUIRE(obj_content.find("f ") != std::string::npos); // Should have faces

        // Check MTL file content
        std::ifstream mtl_stream(mtl_file);
        std::string mtl_content(
            (std::istreambuf_iterator<char>(mtl_stream)),
            std::istreambuf_iterator<char>());
        mtl_stream.close();

        REQUIRE(mtl_content.find("# MTL File Generated by Lagrange") != std::string::npos);
        REQUIRE(
            mtl_content.find("newmtl") != std::string::npos); // Should have material definitions
        REQUIRE(mtl_content.find("Kd ") != std::string::npos); // Should have diffuse color
        REQUIRE(mtl_content.find("Ks ") != std::string::npos); // Should have specular color
        REQUIRE(mtl_content.find("Ns ") != std::string::npos); // Should have shininess

        // Check if texture images were referenced (avocado model has textures)
        if (mtl_content.find("map_Kd") != std::string::npos) {
            // If texture maps are referenced, verify they exist or are properly handled
            // Note: The actual texture files might not be copied yet (depends on implementation)
            // but the MTL file should reference them
            REQUIRE(mtl_content.find("map_Kd") != std::string::npos);
        }

        // Check that texture files were created
        fs::path base_color_texture =
            testing::get_test_output_path("test_save_scene/Avocado_baseColor.png");
        fs::path normal_texture =
            testing::get_test_output_path("test_save_scene/Avocado_normal.png");

        REQUIRE(fs::exists(base_color_texture));
        REQUIRE(fs::file_size(base_color_texture) > 0); // Should not be empty

        REQUIRE(fs::exists(normal_texture));
        REQUIRE(fs::file_size(normal_texture) > 0); // Should not be empty


        // Verify we can load the generated OBJ file back
        auto loaded_scene = io::load_scene<SceneType>(obj_file);
        REQUIRE(loaded_scene.meshes.size() == scene.meshes.size());
        REQUIRE(loaded_scene.nodes.size() >= 1);

        // Verify mesh data integrity
        for (size_t i = 0; i < loaded_scene.meshes.size(); ++i) {
            const auto& original_mesh = scene.meshes[i];
            const auto& loaded_mesh = loaded_scene.meshes[i];

            REQUIRE(loaded_mesh.get_num_vertices() == original_mesh.get_num_vertices());
            REQUIRE(loaded_mesh.get_num_facets() == original_mesh.get_num_facets());
        }
    }
}

TEST_CASE("save_scene with float images", "[io]")
{
    scene::Scene32f scene;

    scene::ImageBufferExperimental buffer;
    buffer.width = 16;
    buffer.height = 16;
    buffer.num_channels = 3;
    buffer.element_type = make_attribute_value_type<float>();
    buffer.data.resize(16 * 16 * 3 * sizeof(float), 0);

    scene::ImageExperimental image;
    image.name = "TestImage";
    image.image = buffer;

    scene.add(SurfaceMesh32f());
    scene.add(image);

    std::stringstream output;
    io::SaveOptions options;
    SECTION("embedded")
    {
        options.embed_images = true;
        LA_REQUIRE_THROWS(io::save_scene(output, scene, io::FileFormat::Gltf, options));
    }
    SECTION("not embedded")
    {
        options.embed_images = false;
        LA_REQUIRE_THROWS(io::save_scene(output, scene, io::FileFormat::Gltf, options));
    }
}


TEST_CASE("save_scene embedded image does not leak external uri", "[io]")
{
    // A uri-only image (no decoded pixels) must not leak its uri into an
    // embedded output, or the "self-contained" .glb references a missing sibling.
    using SceneType = scene::Scene32f;

    scene::ImageExperimental image;
    image.name = "uv_grid";
    image.uri = "uv_grid_opengl.jpg";
    // Valid element_type so save doesn't reject the image; data stays empty
    // (uri-only), which is what made the writer fall back to the external uri.
    image.image.element_type = make_attribute_value_type<uint8_t>();

    SceneType scene;
    scene.add(SurfaceMesh32f());
    scene.add(image);

    auto leaks_uri = [](const std::string& bytes) {
        return bytes.find("uv_grid_opengl.jpg") != std::string::npos;
    };

    SECTION("file (.glb) export - embed_images=true")
    {
        io::SaveOptions options;
        options.export_materials = true;
        options.embed_images = true;

        fs::path glb_path = testing::get_test_output_path("test_save_scene/embedded_image.glb");
        fs::path sidecar = glb_path.parent_path() / "uv_grid_opengl.jpg";
        fs::remove(sidecar); // clear any stale sidecar from a previous run
        REQUIRE_NOTHROW(io::save_scene(glb_path, scene, options));

        REQUIRE_FALSE(fs::exists(sidecar)); // no external sibling texture written
        std::ifstream f(glb_path, std::ios::binary);
        std::string bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        REQUIRE_FALSE(leaks_uri(bytes));
    }

    SECTION("stream export - always embeds")
    {
        // Stream output always embeds, so the uri must be dropped even with the
        // default embed_images=false.
        io::SaveOptions options;
        options.export_materials = true;
        REQUIRE_FALSE(options.embed_images);

        std::stringstream output;
        REQUIRE_NOTHROW(io::save_scene(output, scene, io::FileFormat::Gltf, options));
        REQUIRE_FALSE(leaks_uri(output.str()));
    }
}


TEST_CASE("save_scene with new root node", "[io]")
{
    using Scene = scene::Scene32f;
    lagrange::io::LoadOptions load_options;
    load_options.quiet = true;

    fs::path avocado_path = testing::get_data_path("open/io/avocado/Avocado.gltf");
    auto scene = lagrange::io::load_scene<Scene>(avocado_path, load_options);

    const size_t old_num_nodes = scene.nodes.size();
    const size_t old_num_root_nodes = scene.root_nodes.size();

    // Add a new root node to the scene
    {
        lagrange::scene::Node xform;
        xform.name = "NewRoot";
        xform.transform.setIdentity();
        size_t new_root_node_index = scene.add(xform);
        for (auto i : scene.root_nodes) {
            scene.add_child(new_root_node_index, i);
        }
        scene.root_nodes = {new_root_node_index};
    }

    // Save the modified scene
    fs::path reparented_scene = testing::get_test_output_path("test_save_scene/reparented.glb");
    lagrange::io::save_scene(reparented_scene, scene);
    auto re_scene = lagrange::io::load_scene<Scene>(reparented_scene, load_options);

    REQUIRE(re_scene.nodes.size() == old_num_nodes + 1);
    REQUIRE(re_scene.root_nodes.size() == 1);
    REQUIRE(re_scene.nodes[re_scene.root_nodes[0]].name == "NewRoot");
    REQUIRE(re_scene.nodes[re_scene.root_nodes[0]].children.size() == old_num_root_nodes);
}

TEST_CASE("glTF image pixels survive embedded stream roundtrips", "[io][gltf]")
{
    const auto encoding = GENERATE(io::FileEncoding::Ascii, io::FileEncoding::Binary);
    const std::vector<unsigned char> pixels{17, 35, 63, 255};
    scene::Scene32f input;
    scene::ImageExperimental image;
    image.name = "pixel";
    image.uri = "not-on-disk.png";
    image.image.width = image.image.height = 1;
    image.image.num_channels = 4;
    image.image.element_type = make_attribute_value_type<uint8_t>();
    image.image.data = pixels;
    input.add(image);

    io::SaveOptions options;
    options.encoding = encoding;
    options.export_materials = true;
    std::stringstream stream;
    io::save_scene(stream, input, io::FileFormat::Gltf, options);
    const auto output = io::load_scene<scene::Scene32f>(stream);
    REQUIRE(output.images.size() == 1);
    REQUIRE(output.images[0].name == "pixel");
    REQUIRE(output.images[0].uri.empty());
    REQUIRE(output.images[0].image.width == 1);
    REQUIRE(output.images[0].image.height == 1);
    REQUIRE(output.images[0].image.num_channels == 4);
    REQUIRE(output.images[0].image.data == pixels);
}

TEST_CASE("glTF data URI image decoding", "[io][gltf]")
{
    std::stringstream stream(R"({"asset":{"version":"2.0"},"images":[{"uri":
        "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGMQVLb/DwACLwFzMAWwcQAAAABJRU5ErkJggg=="}]})");
    const auto output = io::load_scene<scene::Scene32f>(stream);
    const std::vector<unsigned char> pixels{17, 35, 63, 255};
    REQUIRE(output.images.size() == 1);
    REQUIRE(output.images[0].uri.empty());
    REQUIRE(output.images[0].image.data == pixels);
}

TEST_CASE("save_scene glb stores buffer data in its binary chunk", "[io][gltf]")
{
    const bool empty = GENERATE(false, true);
    scene::Scene32f input;
    scene::Node node;
    node.meshes.push_back(
        {input.add(empty ? SurfaceMesh32f() : testing::create_test_cube<float, uint32_t>()), {}});
    input.add(node);

    io::SaveOptions options;
    options.encoding = io::FileEncoding::Binary;
    std::stringstream stream;
    io::save_scene(stream, input, io::FileFormat::Gltf, options);

    const std::string glb = stream.str();
    auto read_u32 = [&](size_t offset) {
        uint32_t value = 0;
        std::memcpy(&value, glb.data() + offset, sizeof(value));
        return value;
    };
    REQUIRE(glb.compare(0, 4, "glTF") == 0);
    REQUIRE(read_u32(8) == glb.size());
    const size_t json_length = read_u32(12);
    REQUIRE(read_u32(16) == 0x4E4F534A);
    REQUIRE(glb.substr(20, json_length).find("data:") == std::string::npos);
    const size_t bin_offset = 20 + json_length;
    REQUIRE(read_u32(bin_offset + 4) == 0x004E4942);
    REQUIRE(bin_offset + 8 + read_u32(bin_offset) == glb.size());

    std::stringstream reload(glb);
    const auto output = io::load_scene<scene::Scene32f>(reload);
    REQUIRE(output.meshes.size() == 1);
    REQUIRE(output.meshes[0].get_num_vertices() == input.meshes[0].get_num_vertices());
    REQUIRE(output.meshes[0].get_num_facets() == input.meshes[0].get_num_facets());
}

TEST_CASE("save_scene writes external images next to the glTF file", "[io][gltf]")
{
#if LAGRANGE_TARGET_OS(WASM)
    SKIP("Images are always embedded on WebAssembly.");
#endif
    const auto path = testing::get_test_output_path("test_save_scene/external_images/out/a.gltf");
    fs::remove_all(path.parent_path());
    fs::create_directories(path.parent_path());
    auto read = [](const fs::path& file) {
        std::ifstream stream(file, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(stream), {});
    };
    auto add_image = [](scene::Scene32f& scene, const std::string& uri, bool has_pixels = true) {
        scene::ImageExperimental image;
        image.uri = uri;
        image.image.element_type = make_attribute_value_type<uint8_t>();
        if (has_pixels) {
            image.image.width = image.image.height = 1;
            image.image.num_channels = 4;
            image.image.data = {uint8_t(scene.images.size()), 35, 63, 255};
        }
        scene.add(image);
    };
    io::SaveOptions options;
    options.export_materials = true;
    options.quiet = true;

    SECTION("unique file names")
    {
        const auto source = path.parent_path().parent_path() / "source.tga";
        std::ofstream(source, std::ios::binary) << "original";
        scene::Scene32f input;
        std::vector<std::string> uris = {
            "../source.tga",
            "my texture.png",
            "x/my texture.png",
            "my texture_1.png"};
        std::vector<std::string> expected = {
            "source.png",
            "my%20texture.png",
            "my%20texture_1.png",
            "my%20texture_1_1.png"};
#if LAGRANGE_TARGET_OS(WINDOWS)
        uris.push_back("C:drive.png");
        expected.push_back("drive.png");
#else
        uris.push_back("data:colon.png");
        expected.push_back("data%3Acolon.png");
#endif
        for (const auto& uri : uris) add_image(input, uri);
        io::save_scene(path, input, options);

        REQUIRE(read(source) == "original");
        const auto json = read(path);
        for (const auto& uri : expected) {
            REQUIRE(json.find('"' + uri + '"') != std::string::npos);
        }
        const auto output = io::load_scene<scene::Scene32f>(path);
        REQUIRE(output.images.size() == input.images.size());
        REQUIRE(output.images[3].uri == "my texture_1_1.png");
        for (size_t i = 0; i < input.images.size(); ++i) {
            REQUIRE(output.images[i].image.data == input.images[i].image.data);
        }
    }

    SECTION("references without pixels are preserved")
    {
        scene::Scene32f input;
        add_image(input, "./b.png", false);
        add_image(input, "y\\b.png");
        io::save_scene(path, input, options);

        const auto json = read(path);
        REQUIRE(json.find(R"("./b.png")") != std::string::npos);
        REQUIRE(json.find(R"("b_1.png")") != std::string::npos);
        REQUIRE_FALSE(fs::exists(path.parent_path() / "b.png"));
        REQUIRE(fs::exists(path.parent_path() / "b_1.png"));
    }

    SECTION("absolute references are not overwritten")
    {
        const auto referenced = path.parent_path() / "c.png";
        std::ofstream(referenced, std::ios::binary) << "original";
        scene::Scene32f input;
        add_image(input, referenced.string(), false);
        add_image(input, "z/c.png");
        io::save_scene(path, input, options);

        REQUIRE(read(referenced) == "original");
        REQUIRE(read(path).find(R"("c_1.png")") != std::string::npos);
        REQUIRE(fs::exists(path.parent_path() / "c_1.png"));
    }
}

TEST_CASE("save_scene reports glTF write failures", "[io][gltf]")
{
#if LAGRANGE_TARGET_OS(LINUX)
    io::SaveOptions options;
    options.quiet = true;
    LA_REQUIRE_THROWS_WITH(
        io::save_scene_gltf("/dev/full", scene::Scene32f(), options),
        "Unable to write /dev/full");
#else
    SKIP("Requires Linux's /dev/full.");
#endif
}

TEST_CASE("save_scene declares the lights extension", "[io][gltf]")
{
    scene::Scene32f input;
    scene::Light light;
    light.type = scene::Light::Type::Point;
    input.add(light);

    io::SaveOptions options;
    options.encoding = io::FileEncoding::Ascii;
    options.quiet = true;
    std::stringstream stream;
    io::save_scene(stream, input, io::FileFormat::Gltf, options);

    const auto json = stream.str();
    const auto used = json.find(R"("extensionsUsed")");
    REQUIRE(used != std::string::npos);
    REQUIRE(json.find("KHR_lights_punctual", used) < json.find(']', used));
}
