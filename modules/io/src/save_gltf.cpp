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

// this .cpp provides implementations for functions defined in those headers:
#include <lagrange/io/api.h>
#include <lagrange/io/save_mesh_gltf.h>
#include <lagrange/io/save_scene_gltf.h>
#include <lagrange/io/save_simple_scene_gltf.h>

// ====

#include <lagrange/Attribute.h>
#include <lagrange/AttributeValueType.h>
#include <lagrange/Logger.h>
#include <lagrange/SurfaceMeshTypes.h>
#include <lagrange/attribute_names.h>
#include <lagrange/foreach_attribute.h>
#include <lagrange/internal/constants.h>
#include <lagrange/internal/string_from_scalar.h>
#include <lagrange/scene/SceneTypes.h>
#include <lagrange/scene/SimpleSceneTypes.h>
#include <lagrange/scene/scene_utils.h>
#include <lagrange/triangulate_polygonal_facets.h>
#include <lagrange/utils/assert.h>
#include <lagrange/utils/build.h>
#include <lagrange/utils/fmt/format.h>
#include <lagrange/utils/safe_cast.h>
#include <lagrange/utils/strings.h>
#include <lagrange/views.h>

#include "internal/convert_attribute_utils.h"

#include "gltf_utils.h"

#include <stb_image_write.h>

#include <fstream>
#include <limits>
#include <memory>
#include <ostream>
#include <unordered_set>
#include <utility>

namespace lagrange::io {

//
// Important:
// gltf standard requires all accessors of the same primitive to have the same count and indexing.
// This means all attributes must be indexed in the same way. This includes including positions,
// UVs, normals, etc.
// Lagrange supports indexing attributes in different ways. For example, on a cube, we can have 8
// vertices, but 14 UV coordinates, but this would be invalid in the gltf export.
//
// We call `unify_index_buffer` if options.attribute_conversion_policy == ConvertAsNeeded
//

namespace {

struct GltfModel
{
    using Allocation = std::unique_ptr<void, void (*)(void*)>;
    std::vector<Allocation> storage;
    tg3_asset asset{};
    int32_t default_scene = 0;
    std::vector<tg3_accessor> accessors;
    std::vector<tg3_buffer> buffers;
    std::vector<tg3_buffer_view> buffer_views;
    std::vector<tg3_mesh> meshes;
    std::vector<tg3_node> nodes;
    std::vector<tg3_scene> scenes;
    std::vector<tg3_light> lights;
    std::vector<tg3_camera> cameras;
    std::vector<tg3_image> images;
    std::vector<tg3_material> materials;
    std::vector<tg3_texture> textures;
    std::vector<tg3_str> extensions_used;
    std::vector<std::vector<uint8_t>> buffer_data;
    std::vector<std::pair<fs::path, std::vector<uint8_t>>> image_files;

    template <typename T>
    T* allocate(size_t count)
    {
        Allocation memory(new T[count], [](void* data) { delete[] static_cast<T*>(data); });
        auto* result = static_cast<T*>(memory.get());
        storage.push_back(std::move(memory));
        return result;
    }

    template <typename T>
    const T* copy(span<const T> data)
    {
        if (data.empty()) return nullptr;
        auto* result = allocate<T>(data.size());
        std::copy(data.begin(), data.end(), result);
        return result;
    }

    template <typename T>
    const T* copy(std::initializer_list<T> data)
    {
        return copy<T>({data.begin(), data.size()});
    }

    tg3_str string(std::string_view text)
    {
        return {copy<char>({text.data(), text.size()}), safe_cast<uint32_t>(text.size())};
    }

    tg3_model get() const
    {
        tg3_model model{};
        model.asset = asset;
        model.default_scene = default_scene;
        model.accessors = accessors.data();
        model.accessors_count = safe_cast<uint32_t>(accessors.size());
        model.buffers = buffers.data();
        model.buffers_count = safe_cast<uint32_t>(buffers.size());
        model.buffer_views = buffer_views.data();
        model.buffer_views_count = safe_cast<uint32_t>(buffer_views.size());
        model.meshes = meshes.data();
        model.meshes_count = safe_cast<uint32_t>(meshes.size());
        model.nodes = nodes.data();
        model.nodes_count = safe_cast<uint32_t>(nodes.size());
        model.scenes = scenes.data();
        model.scenes_count = safe_cast<uint32_t>(scenes.size());
        model.lights = lights.data();
        model.lights_count = safe_cast<uint32_t>(lights.size());
        model.cameras = cameras.data();
        model.cameras_count = safe_cast<uint32_t>(cameras.size());
        model.images = images.data();
        model.images_count = safe_cast<uint32_t>(images.size());
        model.materials = materials.data();
        model.materials_count = safe_cast<uint32_t>(materials.size());
        model.textures = textures.data();
        model.textures_count = safe_cast<uint32_t>(textures.size());
        model.extensions_used = extensions_used.data();
        model.extensions_used_count = safe_cast<uint32_t>(extensions_used.size());
        return model;
    }
};

tg3_node make_gltf_node()
{
    tg3_node node{};
    node.camera = node.skin = node.mesh = node.light = node.emitter = -1;
    node.rotation[3] = 1;
    std::fill_n(node.scale, 3, 1);
    return node;
}

tg3_value convert_value(GltfModel& model, const scene::Value& value)
{
    tg3_value result{};
    switch (value.get_type_index()) {
    case scene::Value::bool_index():
        result.type = TG3_VALUE_BOOL;
        result.bool_val = value.get_bool();
        break;
    case scene::Value::int_index():
        result.type = TG3_VALUE_INT;
        result.int_val = value.get_int();
        break;
    case scene::Value::real_index():
        result.type = TG3_VALUE_REAL;
        result.real_val = value.get_real();
        break;
    case scene::Value::string_index():
        result.type = TG3_VALUE_STRING;
        result.string_val = model.string(value.get_string());
        break;
    case scene::Value::buffer_index(): {
        result.type = TG3_VALUE_BINARY;
        const auto& data = value.get_buffer();
        result.binary_val = {model.copy<uint8_t>(data), data.size()};
        break;
    }
    case scene::Value::array_index(): {
        result.type = TG3_VALUE_ARRAY;
        std::vector<tg3_value> data;
        for (size_t i = 0; i < value.size(); ++i) data.push_back(convert_value(model, value[i]));
        result.array_data = model.copy<tg3_value>(data);
        result.array_count = safe_cast<uint32_t>(data.size());
        break;
    }
    case scene::Value::object_index(): {
        result.type = TG3_VALUE_OBJECT;
        std::vector<tg3_kv_pair> data;
        for (const auto& [key, val] : value.get_object())
            data.push_back({model.string(key), convert_value(model, val)});
        result.object_data = model.copy<tg3_kv_pair>(data);
        result.object_count = safe_cast<uint32_t>(data.size());
        break;
    }
    default: break;
    }
    return result;
}

tg3_extras_ext convert_extension_map(
    GltfModel& model,
    const scene::Extensions& extensions,
    const SaveOptions& options)
{
    auto values = extensions.data;
    for (const auto& [key, value] : extensions.user_data) {
        for (const auto* converter : options.extension_converters) {
            if (converter->can_write(key)) values.emplace(key, converter->write(value));
        }
    }
    std::vector<tg3_extension> entries;
    for (const auto& [key, value] : values)
        entries.push_back({model.string(key), convert_value(model, value)});
    tg3_extras_ext result{};
    result.extensions = model.copy<tg3_extension>(entries);
    result.extensions_count = safe_cast<uint32_t>(entries.size());
    return result;
}

// glTF mime_type from an image uri's extension.
std::string mime_type_from_uri(const fs::path& uri, bool quiet)
{
    const std::string ext = to_lower(uri.extension().string());
    if (ext == ".jpg" || ext == ".jpeg") return "image/jpeg";
    if (ext == ".png") return "image/png";
    if (!quiet) {
        logger().warn(
            "Unrecognized image extension '{}', defaulting to 'image/png' for image '{}'. "
            "Consider changing the extension to .jpg or .png for better compatibility.",
            ext,
            uri.string());
    }
    return "image/png";
}

// Whether images will actually be embedded by the writer (see save_gltf below).
bool effective_embed_images(const SaveOptions& options)
{
#if LAGRANGE_TARGET_COMPILER(EMSCRIPTEN)
    // External image writes may silently fail on the Emscripten virtual filesystem; always embed.
    (void)options;
    return true;
#else
    return options.embed_images;
#endif
}

void write_bytes(std::ostream& output, span<const uint8_t> data)
{
    output.write(
        reinterpret_cast<const char*>(data.data()),
        safe_cast<std::streamsize>(data.size()));
}

// Size of a 4-byte aligned GLB chunk payload.
uint64_t padded(uint64_t size)
{
    return (size + 3) & ~uint64_t(3);
}

// Serialized glTF JSON, allocated by TinyGLTF.
struct GltfJson
{
    std::unique_ptr<uint8_t, void (*)(uint8_t*)> data{nullptr, [](uint8_t* bytes) {
                                                          tg3_write_free(bytes, nullptr);
                                                      }};
    size_t size = 0;
};

// GLB stores buffer 0 in its BIN chunk; ASCII glTF embeds every buffer as a data URI.
const std::vector<uint8_t>* glb_buffer(const GltfModel& model)
{
    return model.buffer_data.empty() ? nullptr : &model.buffer_data.front();
}

uint64_t glb_size(const GltfJson& json, const std::vector<uint8_t>* bin)
{
    return 12 + 8 + padded(json.size) + (bin ? 8 + padded(bin->size()) : 0);
}

// Serializes and validates everything before any output is written.
GltfJson serialize_gltf(const GltfModel& model, bool binary)
{
    tg3_write_options write_options{};
    tg3_write_options_init(&write_options);
    write_options.embed_buffers = !binary;
    write_options.pretty_print = 1;
    tinygltf3::ErrorStack errors;
    const auto native_model = model.get();
    uint8_t* data = nullptr;
    uint64_t size = 0;
    const auto code =
        tg3_write_to_memory(&native_model, errors.get(), &data, &size, &write_options);
    GltfJson json;
    json.data.reset(data);
    json.size = safe_cast<size_t>(size);
    check_gltf_errors(code, errors);
    if (binary && (model.buffers.size() > 1 ||
                   glb_size(json, glb_buffer(model)) > std::numeric_limits<uint32_t>::max())) {
        throw Error("glTF binary output exceeds the 4 GiB GLB size limit");
    }
    return json;
}

void write_gltf(std::ostream& output, const GltfModel& model, const GltfJson& json, bool binary)
{
    const span<const uint8_t> json_data(json.data.get(), json.size);
    if (!binary) {
        write_bytes(output, json_data);
    } else {
        auto write_u32 = [&](uint64_t value) {
            const uint8_t bytes[] = {
                uint8_t(value),
                uint8_t(value >> 8),
                uint8_t(value >> 16),
                uint8_t(value >> 24)};
            write_bytes(output, bytes);
        };
        const auto* bin = glb_buffer(model);
        write_u32(0x46546C67); // "glTF"
        write_u32(2);
        write_u32(glb_size(json, bin));
        write_u32(padded(json.size));
        write_u32(0x4E4F534A); // "JSON"
        write_bytes(output, json_data);
        output << std::string(padded(json.size) - json.size, ' ');
        if (bin) {
            write_u32(padded(bin->size()));
            write_u32(0x004E4942); // "BIN\0"
            write_bytes(output, *bin);
            output << std::string(padded(bin->size()) - bin->size(), '\0');
        }
    }
    if (!output) throw Error("Unable to write glTF output");
}

void save_gltf(const fs::path& filename, const GltfModel& model, const SaveOptions& options)
{
    fs::path parent_dir = filename.parent_path();
    if (!parent_dir.empty() && !fs::exists(parent_dir)) fs::create_directories(parent_dir);

    bool binary = to_lower(filename.extension().string()) == ".glb";
    if (binary && options.encoding != FileEncoding::Binary) {
        logger().warn("Saving mesh in binary due to `.glb` extension.");
    } else if (!binary && options.encoding != FileEncoding::Ascii) {
        // this is extremely common, since the default value of `encoding` is binary.
        // But trying to save as `.gltf` is explicit enough, so skip this message.

        // logger().warn("Saving mesh in ascii due to `.gltf` extension.");
    }

    const auto json = serialize_gltf(model, binary);
    for (const auto& [name, data] : model.image_files) {
        std::ofstream output(parent_dir / name, std::ios::binary);
        write_bytes(output, data);
        output.close();
        if (!output) throw Error(format("Unable to write glTF image {}", name.string()));
    }
    std::ofstream output(filename, std::ios::binary);
    if (!output) throw Error(format("Unable to open {}", filename.string()));
    write_gltf(output, model, json, binary);
    output.close();
    if (!output) throw Error(format("Unable to write {}", filename.string()));
}

void save_gltf(std::ostream& output_stream, const GltfModel& model, const SaveOptions& options)
{
    const bool binary = options.encoding == FileEncoding::Binary;
    write_gltf(output_stream, model, serialize_gltf(model, binary), binary);
}

// returns data, tmp
template <typename from_t, typename to_t>
span<const to_t> get_attribute_as(span<const from_t> data, std::vector<to_t>& tmp)
{
    if constexpr (std::is_same_v<from_t, to_t>) {
        return data;
    } else {
        tmp.resize(data.size());
        for (size_t i = 0; i < data.size(); ++i) {
            tmp[i] = to_t(data[i]);
        }
        return tmp;
    }
}

// returns buffer_index, byte_offset, byte_length
template <typename T>
std::tuple<int, size_t, size_t> write_to_buffer(GltfModel& model, span<const T> data)
{
    if (model.buffers.empty()) {
        model.buffers.push_back(tg3_buffer{});
        model.buffer_data.emplace_back();
    }
    constexpr uint64_t buffer_max_size = (uint64_t(1) << 32) - 1;
    const size_t byte_length = data.size_bytes();
    la_runtime_assert(byte_length <= buffer_max_size);
    size_t byte_offset = (model.buffer_data.back().size() + 3) & ~size_t(3);
    if (byte_offset > buffer_max_size - byte_length) {
        model.buffers.push_back(tg3_buffer{});
        model.buffer_data.emplace_back();
        byte_offset = 0;
    }
    auto& buffer = model.buffer_data.back();
    buffer.resize(byte_offset + byte_length);
    if (byte_length) std::memcpy(buffer.data() + byte_offset, data.data(), byte_length);
    model.buffers.back().data = {buffer.data(), buffer.size()};
    model.buffers.back().byte_length = buffer.size();
    return {safe_cast<int>(model.buffers.size() - 1), byte_offset, byte_length};
}

template <typename Scalar, typename Index>
void populate_vertices(
    GltfModel& model,
    std::vector<tg3_str_int_pair>& attributes,
    const SurfaceMesh<Scalar, Index>& lmesh)
{
    std::vector<float> tmp;
    span<const float> data =
        get_attribute_as<Scalar, float>(lmesh.get_vertex_to_position().get_all(), tmp);
    auto [buffer_index, byte_offset, byte_length] = write_to_buffer<float>(model, data);

    tg3_buffer_view buffer_view{};
    buffer_view.buffer = buffer_index;
    buffer_view.byte_length = byte_length;
    buffer_view.byte_offset = byte_offset;
    buffer_view.target = TG3_TARGET_ARRAY_BUFFER;
    int buffer_view_index = int(model.buffer_views.size());
    model.buffer_views.push_back(buffer_view);

    tg3_accessor accessor{};
    accessor.buffer_view = buffer_view_index;
    accessor.component_type = TG3_COMPONENT_TYPE_FLOAT;
    accessor.type = TG3_TYPE_VEC3;
    accessor.count = lmesh.get_num_vertices();
    auto V = vertex_view(lmesh);
    if (V.rows() > 0) {
        auto bb_max = V.colwise().maxCoeff();
        auto bb_min = V.colwise().minCoeff();
        accessor.max_values =
            model.copy<double>({double(bb_max(0)), double(bb_max(1)), double(bb_max(2))});
        accessor.max_values_count = 3;
        accessor.min_values =
            model.copy<double>({double(bb_min(0)), double(bb_min(1)), double(bb_min(2))});
        accessor.min_values_count = 3;
    } else {
        accessor.max_values = model.copy<double>({0, 0, 0});
        accessor.max_values_count = 3;
        accessor.min_values = model.copy<double>({0, 0, 0});
        accessor.min_values_count = 3;
    }
    int accessor_index = int(model.accessors.size());
    model.accessors.push_back(accessor);

    attributes.push_back(tg3_str_int_pair{model.string("POSITION"), accessor_index});
}

template <typename Scalar, typename Index>
void populate_facets(
    GltfModel& model,
    tg3_primitive& primitive,
    const SurfaceMesh<Scalar, Index>& lmesh)
{
    // TODO: Does gltf require uint32_t as index type?
    std::vector<uint32_t> tmp;
    span<const uint32_t> data =
        get_attribute_as<Index, uint32_t>(lmesh.get_corner_to_vertex().get_all(), tmp);

    auto [buffer_index, byte_offset, byte_length] = write_to_buffer<uint32_t>(model, data);

    tg3_buffer_view buffer_view{};
    buffer_view.buffer = buffer_index;
    buffer_view.byte_length = byte_length;
    buffer_view.byte_offset = byte_offset;
    buffer_view.target = TG3_TARGET_ELEMENT_ARRAY_BUFFER;
    int buffer_view_index = int(model.buffer_views.size());
    model.buffer_views.push_back(buffer_view);

    tg3_accessor accessor{};
    accessor.buffer_view = buffer_view_index;
    accessor.component_type = TG3_COMPONENT_TYPE_UNSIGNED_INT;
    accessor.type = TG3_TYPE_SCALAR;
    accessor.count = lmesh.get_num_facets() * lmesh.get_vertex_per_facet();
    int accessor_index = int(model.accessors.size());
    model.accessors.push_back(accessor);

    primitive.indices = accessor_index;
}

template <typename Scalar, typename Index>
void populate_attributes(
    GltfModel& model,
    std::vector<tg3_str_int_pair>& attributes,
    const SurfaceMesh<Scalar, Index>& lmesh,
    const SaveOptions& options)
{
    bool found_normal = false;
    bool found_tangent = false;
    int texcoord_count = 0;
    int color_count = 0;
    // TODO: The following is an O(N^2) approach, rewrite it to be O(N).
    seq_foreach_named_attribute_read(lmesh, [&](std::string_view name, auto&& attr) {
        // TODO: change this for the attribute visitor that takes id and simplify this.

        if (lmesh.attr_name_is_reserved(name)) return;
        if (attr.get_usage() == AttributeUsage::String) return;
        AttributeId id = lmesh.get_attribute_id(name);
        if (options.output_attributes == SaveOptions::OutputAttributes::SelectedOnly) {
            if (std::find(
                    options.selected_attributes.begin(),
                    options.selected_attributes.end(),
                    id) == options.selected_attributes.end()) {
                return;
            }
        }
        using AttributeType = std::decay_t<decltype(attr)>;
        using ValueType = typename AttributeType::ValueType;

        if constexpr (AttributeType::IsIndexed) {
            const auto& indices = attr.indices();
            if (vector_view(indices) != vector_view(lmesh.get_corner_to_vertex())) {
                // Indexed attributes are supported IF their indexing matches the vertices.
                // This should be the case if you call `unify_index_buffer`
                if (!options.quiet) {
                    logger().warn(
                        "Skipping attribute `{}`: unsupported non-indexed. Consider calling "
                        "`unify_index_buffer`",
                        name);
                }
                return;
            }
        }

        tg3_accessor accessor{};
        if constexpr (std::is_same_v<ValueType, char>) {
            accessor.component_type = TG3_COMPONENT_TYPE_BYTE;
        } else if constexpr (std::is_same_v<ValueType, unsigned char>) {
            accessor.component_type = TG3_COMPONENT_TYPE_UNSIGNED_BYTE;
        } else if constexpr (std::is_same_v<ValueType, uint16_t>) {
            accessor.component_type = TG3_COMPONENT_TYPE_UNSIGNED_SHORT;
        } else if constexpr (
            std::is_same_v<ValueType, unsigned int> || std::is_same_v<ValueType, uint32_t>) {
            accessor.component_type = TG3_COMPONENT_TYPE_UNSIGNED_INT;
        } else if constexpr (
            std::is_same_v<ValueType, int> || std::is_same_v<ValueType, int32_t> ||
            std::is_same_v<ValueType, int64_t> || std::is_same_v<ValueType, uint64_t> ||
            std::is_same_v<ValueType, size_t>) {
            // special case: convert signed to unsigned, and 64 bits to 32 bits
            accessor.component_type = TG3_COMPONENT_TYPE_UNSIGNED_INT;
        } else if constexpr (std::is_same_v<ValueType, float>) {
            accessor.component_type = TG3_COMPONENT_TYPE_FLOAT;
        } else if constexpr (std::is_same_v<ValueType, double>) {
            // special case: convert double to float
            accessor.component_type = TG3_COMPONENT_TYPE_FLOAT;
        } else {
            if (!options.quiet) {
                logger().warn(
                    "Skipping attribute `{}`: unsupported type {}",
                    name,
                    internal::string_from_scalar<ValueType>());
            }
            return;
        }

        switch (attr.get_num_channels()) {
        case 1: accessor.type = TG3_TYPE_SCALAR; break;
        case 2: accessor.type = TG3_TYPE_VEC2; break;
        case 3: accessor.type = TG3_TYPE_VEC3; break;
        case 4: accessor.type = TG3_TYPE_VEC4; break;
        // note that we have no way to know if the type should be MAT2 instead
        case 9: accessor.type = TG3_TYPE_MAT3; break;
        case 16: accessor.type = TG3_TYPE_MAT4; break;
        default:
            if (!options.quiet) {
                logger().warn(
                    "Skipping attribute `{}`: unsupported number of channels {}",
                    name,
                    attr.get_num_channels());
            }
            return;
        }

        std::string name_uppercase = to_upper(std::string(name));
        if (attr.get_usage() == AttributeUsage::Normal) {
            if (found_normal) {
                name_uppercase = "_" + name_uppercase;
                if (!options.quiet) {
                    logger().warn(
                        "Found multiple attributes for normal, saving `{}` as `{}`.",
                        name,
                        name_uppercase);
                }
            } else {
                found_normal = true;
                name_uppercase = "NORMAL";
            }
        } else if (attr.get_usage() == AttributeUsage::Tangent) {
            if (!found_tangent && accessor.type == TG3_TYPE_VEC4) {
                // this is good!
                found_tangent = true;
                name_uppercase = "TANGENT";
            } else if (accessor.type != TG3_TYPE_VEC4) {
                name_uppercase = "_" + name_uppercase;
                if (!options.quiet) {
                    logger().warn(
                        "gltf TANGENT attribute must be in vec4, saving `{}` as `{}`.",
                        name,
                        name_uppercase);
                }
            } else {
                name_uppercase = "_" + name_uppercase;
                if (!options.quiet) {
                    logger().warn(
                        "Found multiple attributes for tangent, saving `{}` as `{}`.",
                        name,
                        name_uppercase);
                }
            }
        } else if (attr.get_usage() == AttributeUsage::Color) {
            name_uppercase = "COLOR_" + std::to_string(color_count);
            ++color_count;
        } else if (attr.get_usage() == AttributeUsage::UV) {
            name_uppercase = "TEXCOORD_" + std::to_string(texcoord_count);
            ++texcoord_count;
        } else {
            // If no previous match, save with the current attribute name.
            // Note that the gltf format is quite strict on the allowed names:
            // POSITION, NORMAL, TANGENT, TEXCOORD_n, COLOR_n, JOINTS_n, and WEIGHTS_n.
            // Custom attributes are allowed ONLY if they start with a leading understore,
            // e.g. _TEMPERATURE. Custom attribute MUST NOT use unsigned int type.
            // https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html#meshes

            if (accessor.component_type == TG3_COMPONENT_TYPE_UNSIGNED_INT) {
                if (!options.quiet) {
                    logger().warn(
                        "gltf mesh attributes cannot use UNSIGNED_INT component type. Skipping "
                        "attribute `{}`",
                        name);
                }
                return;
            }

            if (name_uppercase[0] != '_') {
                name_uppercase = "_" + name_uppercase;
                if (!options.quiet) {
                    logger().warn("Saving attribute `{}` as `{}`.", name, name_uppercase);
                }
            }
        }

        const auto& values = [&]() -> const auto& {
            if constexpr (AttributeType::IsIndexed) {
                return attr.values();
            } else {
                return attr;
            }
        }();

        // we are committed to writing the buffer here. Do not return early after this line.

        int buffer_index;
        size_t byte_offset, byte_length;
        if constexpr (std::is_same_v<ValueType, double>) {
            std::vector<float> tmp;
            span<const float> data = get_attribute_as<ValueType, float>(values.get_all(), tmp);
            std::tie(buffer_index, byte_offset, byte_length) = write_to_buffer<float>(model, data);
        } else if constexpr (
            std::is_same_v<ValueType, int> || std::is_same_v<ValueType, int32_t> ||
            std::is_same_v<ValueType, int64_t> || std::is_same_v<ValueType, uint64_t> ||
            std::is_same_v<ValueType, size_t>) {
            std::vector<uint32_t> tmp;
            span<const uint32_t> data =
                get_attribute_as<ValueType, uint32_t>(values.get_all(), tmp);
            std::tie(buffer_index, byte_offset, byte_length) =
                write_to_buffer<uint32_t>(model, data);
        } else {
            std::vector<ValueType> tmp;
            span<const ValueType> data =
                get_attribute_as<ValueType, ValueType>(values.get_all(), tmp);
            std::tie(buffer_index, byte_offset, byte_length) =
                write_to_buffer<ValueType>(model, data);
        }

        tg3_buffer_view buffer_view{};
        buffer_view.buffer = buffer_index;
        buffer_view.byte_length = byte_length;
        buffer_view.byte_offset = byte_offset;
        buffer_view.target = TG3_TARGET_ARRAY_BUFFER;
        int buffer_view_index = int(model.buffer_views.size());
        model.buffer_views.push_back(buffer_view);

        accessor.buffer_view = buffer_view_index;
        accessor.count = values.get_num_elements();
        int accessor_index = int(model.accessors.size());
        model.accessors.push_back(accessor);

        attributes.push_back(tg3_str_int_pair{model.string(name_uppercase), accessor_index});
    });
}

template <typename Scalar, typename Index>
tg3_primitive create_gltf_primitive(
    GltfModel& model,
    const SurfaceMesh<Scalar, Index>& lmesh,
    const SaveOptions& options)
{
    // Handle index attribute conversion if necessary.
    if (span<const AttributeId> attr_ids{
            options.selected_attributes.data(),
            options.selected_attributes.size()};
        options.attribute_conversion_policy ==
            SaveOptions::AttributeConversionPolicy::ConvertAsNeeded &&
        involve_indexed_attribute(lmesh, attr_ids)) {
        auto [mesh2, attr_ids_2] = remap_indexed_attributes(lmesh, attr_ids);

        SaveOptions options2 = options;
        options2.attribute_conversion_policy =
            SaveOptions::AttributeConversionPolicy::ExactMatchOnly;
        options2.selected_attributes.swap(attr_ids_2);
        return create_gltf_primitive(model, mesh2, options2);
    }

    SurfaceMesh<Scalar, Index> lmesh_copy = lmesh;
    scene::utils::convert_texcoord_uv_st(lmesh_copy);

    tg3_primitive primitive{};
    primitive.material = -1;
    primitive.mode = TG3_MODE_TRIANGLES;
    // Note: Material assignment is handled by the caller who has the proper context
    std::vector<tg3_str_int_pair> attributes;

    populate_vertices(model, attributes, lmesh_copy);
    populate_facets(model, primitive, lmesh_copy);
    populate_attributes(model, attributes, lmesh_copy, options);
    primitive.attributes = model.copy<tg3_str_int_pair>(attributes);
    primitive.attributes_count = safe_cast<uint32_t>(attributes.size());

    return primitive;
}

template <typename Scalar, typename Index>
std::string_view get_mesh_name(const SurfaceMesh<Scalar, Index>& mesh)
{
    if (!mesh.has_attribute(AttributeName::name)) return {};
    const auto id = mesh.get_attribute_id(AttributeName::name);
    // TODO: Use a shared helper to validate an attribute against an AttributeMatcher.
    const auto& attr = mesh.get_attribute_base(id);
    if (attr.get_element_type() != AttributeElement::Value ||
        attr.get_usage() != AttributeUsage::String) {
        return {};
    }
    return mesh.get_metadata(id);
}

template <typename Scalar, typename Index>
tg3_mesh create_gltf_mesh(
    GltfModel& model,
    const SurfaceMesh<Scalar, Index>& lmesh,
    const SaveOptions& options)
{
    tg3_mesh mesh{};
    mesh.name = model.string(get_mesh_name(lmesh));
    mesh.primitives = model.copy<tg3_primitive>({create_gltf_primitive(model, lmesh, options)});
    mesh.primitives_count = 1;
    return mesh;
}

template <typename Scalar, typename Index>
SurfaceMesh<Scalar, Index> ensure_triangulated(
    std::string_view name,
    const SurfaceMesh<Scalar, Index>& lmesh,
    const SaveOptions& options)
{
    if (lmesh.is_triangle_mesh()) {
        return lmesh;
    }
    if (!options.quiet) {
        logger().warn(
            "Mesh `{}` is not a triangle mesh. Triangulating before saving to gltf.",
            name);
    }
    auto mesh = lmesh; // copy
    triangulate_polygonal_facets(mesh);
    return mesh;
}

} // namespace

// =====================================
// save_mesh_gltf.h
// =====================================
template <typename Scalar, typename Index>
void save_mesh_gltf(
    const fs::path& filename,
    const SurfaceMesh<Scalar, Index>& mesh,
    const SaveOptions& options)
{
    scene::SimpleScene<Scalar, Index> scene;
    using AffineTransform = typename decltype(scene)::AffineTransform;

    AffineTransform t = AffineTransform::Identity();
    scene.add_instance({scene.add_mesh(mesh), t});

    save_simple_scene_gltf<Scalar, Index>(filename, scene, options);
}

template <typename Scalar, typename Index>
void save_mesh_gltf(
    std::ostream& output_stream,
    const SurfaceMesh<Scalar, Index>& mesh,
    const SaveOptions& options)
{
    scene::SimpleScene<Scalar, Index> scene;
    using AffineTransform = typename decltype(scene)::AffineTransform;

    AffineTransform t = AffineTransform::Identity();
    scene.add_instance({scene.add_mesh(mesh), t});

    save_simple_scene_gltf<Scalar, Index>(output_stream, scene, options);
}

#define LA_X_save_mesh_gltf(_, S, I)        \
    template LA_IO_API void save_mesh_gltf( \
        const fs::path& filename,           \
        const SurfaceMesh<S, I>& mesh,      \
        const SaveOptions& options);        \
    template LA_IO_API void save_mesh_gltf( \
        std::ostream&,                      \
        const SurfaceMesh<S, I>& mesh,      \
        const SaveOptions& options);
LA_SURFACE_MESH_X(save_mesh_gltf, 0)
#undef LA_X_save_mesh_gltf

// =====================================
// save_simple_scene_gltf.h
// =====================================

template <typename Scalar, typename Index, size_t Dimension>
GltfModel lagrange_simple_scene_to_gltf_model(
    const scene::SimpleScene<Scalar, Index, Dimension>& lscene,
    const SaveOptions& options)
{
    // https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html

    GltfModel model;
    model.asset.generator = model.string("Lagrange");
    model.asset.version = model.string("2.0");

    model.scenes.push_back(tg3_scene{});
    model.default_scene = 0;
    tg3_scene& scene = model.scenes.front();
    std::vector<int32_t> root_nodes;

    for (Index i = 0; i < lscene.get_num_meshes(); ++i) {
        const auto& lmesh = lscene.get_mesh(i);

        // Skip empty meshes and meshes with no instances.
        if (lmesh.get_num_vertices() == 0) continue;
        if (lscene.get_num_instances(i) == 0) continue;

        const auto& tmesh = ensure_triangulated(format("#{}", i), lmesh, options);
        model.meshes.push_back(create_gltf_mesh(model, tmesh, options));

        for (Index j = 0; j < lscene.get_num_instances(i); ++j) {
            const auto& instance = lscene.get_instance(i, j);

            auto node = make_gltf_node();
            node.mesh = safe_cast<int>(model.meshes.size() - 1);
            if constexpr (Dimension == 3) {
                if (!instance.transform.matrix().isIdentity()) {
                    std::copy_n(instance.transform.data(), 16, node.matrix);
                    node.has_matrix = 1;
                }
            } else {
                // TODO: convert 2d transforms to 3d
                if (!options.quiet) {
                    logger().warn("Ignoring 2d instance transforms while saving gltf scene");
                }
            }

            model.nodes.push_back(node);
            root_nodes.push_back(safe_cast<int32_t>(model.nodes.size() - 1));
        }
    }
    scene.nodes = model.copy<int32_t>(root_nodes);
    scene.nodes_count = safe_cast<uint32_t>(root_nodes.size());

    return model;
}

template <typename Scalar, typename Index, size_t Dimension>
void save_simple_scene_gltf(
    const fs::path& filename,
    const scene::SimpleScene<Scalar, Index, Dimension>& lscene,
    const SaveOptions& options)
{
    auto model = lagrange_simple_scene_to_gltf_model(lscene, options);
    save_gltf(filename, model, options);
}

template <typename Scalar, typename Index, size_t Dimension>
void save_simple_scene_gltf(
    std::ostream& output_stream,
    const scene::SimpleScene<Scalar, Index, Dimension>& lscene,
    const SaveOptions& options)
{
    auto model = lagrange_simple_scene_to_gltf_model(lscene, options);
    save_gltf(output_stream, model, options);
}

#define LA_X_save_simple_scene_gltf(_, S, I, D)     \
    template LA_IO_API void save_simple_scene_gltf( \
        const fs::path& filename,                   \
        const scene::SimpleScene<S, I, D>& scene,   \
        const SaveOptions& options);                \
    template LA_IO_API void save_simple_scene_gltf( \
        std::ostream&,                              \
        const scene::SimpleScene<S, I, D>& scene,   \
        const SaveOptions& options);
LA_SIMPLE_SCENE_X(save_simple_scene_gltf, 0);
#undef LA_X_save_simple_scene_gltf


// =====================================
// save_scene_gltf.h
// =====================================

template <typename Scalar, typename Index>
GltfModel lagrange_scene_to_gltf_model(
    const scene::Scene<Scalar, Index>& lscene,
    const SaveOptions& options,
    bool embed_images)
{
    // https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html

    GltfModel model;
    model.asset.generator = model.string("Lagrange");
    model.asset.version = model.string("2.0");

    model.scenes.push_back(tg3_scene{});
    model.default_scene = 0;
    tg3_scene& scene = model.scenes.front();
    scene.name = model.string(lscene.name);

    if (!lscene.extensions.empty()) {
        scene.ext = convert_extension_map(model, lscene.extensions, options);
    }

    for (size_t light_idx = 0; light_idx < lscene.lights.size(); ++light_idx) {
        const auto& llight = lscene.lights[light_idx];
        // note that the gltf support for lights is limited compared to our representation.
        // Information can be lost.
        tg3_light light{};
        light.name = model.string(llight.name);
        std::copy_n(llight.color_diffuse.data(), 3, light.color);
        light.intensity = 1 / llight.attenuation_constant;
        auto light_label = llight.name.empty() ? format("light[{}]", light_idx)
                                               : format("'{}' (index {})", llight.name, light_idx);
        switch (llight.type) {
        case scene::Light::Type::Directional: light.type = model.string("directional"); break;
        case scene::Light::Type::Point: light.type = model.string("point"); break;
        case scene::Light::Type::Spot:
            la_runtime_assert(
                llight.angle_inner_cone.has_value() && llight.angle_outer_cone.has_value(),
                format("Spot light {} must have inner and outer cone angles.", light_label));
            light.type = model.string("spot");
            light.spot.inner_cone_angle = llight.angle_inner_cone.value();
            light.spot.outer_cone_angle = llight.angle_outer_cone.value();
            if (!options.quiet) {
                constexpr double half_pi = lagrange::internal::pi / 2.0;
                if (light.spot.inner_cone_angle < 0 ||
                    light.spot.inner_cone_angle > light.spot.outer_cone_angle ||
                    light.spot.outer_cone_angle > half_pi) {
                    logger().warn(
                        "Spot light {} has invalid cone angles (inner={}, outer={}). "
                        "glTF requires 0 <= inner_cone_angle <= outer_cone_angle <= pi/2.",
                        light_label,
                        light.spot.inner_cone_angle,
                        light.spot.outer_cone_angle);
                }
            }
            break;
        default:
            if (!options.quiet) {
                logger().warn("unsupported light type in GLTF format");
            }
            light.type = model.string("point");
            break;
        }

        if (!llight.extensions.empty()) {
            light.ext = convert_extension_map(model, llight.extensions, options);
        }

        model.lights.push_back(light);
    }
    if (!model.lights.empty()) {
        model.extensions_used.push_back(model.string("KHR_lights_punctual"));
    }

    for (const auto& lcam : lscene.cameras) {
        tg3_camera camera{};
        camera.name = model.string(lcam.name);
        switch (lcam.type) {
        case scene::Camera::Type::Perspective:
            camera.type = model.string("perspective");
            camera.perspective.aspect_ratio = lcam.aspect_ratio;
            camera.perspective.yfov = lcam.get_vertical_fov();
            camera.perspective.znear = lcam.near_plane;
            if (lcam.far_plane.has_value()) {
                camera.perspective.zfar = lcam.far_plane.value();
            }
            break;
        case scene::Camera::Type::Orthographic:
            camera.type = model.string("orthographic");
            camera.orthographic.xmag = lcam.orthographic_width;
            camera.orthographic.ymag = lcam.orthographic_width / lcam.aspect_ratio;
            camera.orthographic.znear = lcam.near_plane;
            camera.orthographic.zfar = lcam.far_plane.value();
            break;
        }
        // TODO: camera may have a position/up/lookAt. This is not allowed in gltf and will be lost.

        if (!lcam.extensions.empty()) {
            camera.ext = convert_extension_map(model, lcam.extensions, options);
        }

        model.cameras.push_back(camera);
    }

    if (options.export_materials) {
        // Generated image files must not shadow images that are only referenced by URI.
        std::unordered_set<std::string> image_names;
        for (const auto& limage : lscene.images) {
            if (limage.image.data.empty()) {
                const auto source = to_utf8(limage.uri);
                image_names.insert(to_lower(to_utf8(limage.uri.lexically_normal())));
                image_names.insert(to_lower(source.substr(source.find_last_of("/\\") + 1)));
            }
        }
        for (const auto& limage : lscene.images) {
            tg3_image image{};
            image.name = model.string(limage.name);

            image.buffer_view = -1;
            const auto& buffer = limage.image;
            if (buffer.element_type == AttributeValueType::e_float ||
                buffer.element_type == AttributeValueType::e_double)
                throw Error("Saving floating-point images is not supported in glTF");
            const auto mime_type = mime_type_from_uri(limage.uri, options.quiet);
            image.mime_type = model.string(mime_type);
            std::vector<uint8_t> encoded;
            if (!buffer.data.empty()) {
                if (buffer.element_type != AttributeValueType::e_uint8_t)
                    throw Error("glTF image encoding requires uint8 pixels");
                auto write = [](void* context, void* bytes, int size) {
                    auto& output = *static_cast<std::vector<uint8_t>*>(context);
                    const auto* begin = static_cast<const uint8_t*>(bytes);
                    output.insert(output.end(), begin, begin + size);
                };
                const auto width = safe_cast<int>(buffer.width),
                           height = safe_cast<int>(buffer.height),
                           channels = safe_cast<int>(buffer.num_channels);
                const int success = mime_type == "image/jpeg" ? stbi_write_jpg_to_func(
                                                                    write,
                                                                    &encoded,
                                                                    width,
                                                                    height,
                                                                    channels,
                                                                    buffer.data.data(),
                                                                    100)
                                                              : stbi_write_png_to_func(
                                                                    write,
                                                                    &encoded,
                                                                    width,
                                                                    height,
                                                                    channels,
                                                                    buffer.data.data(),
                                                                    width * channels);
                if (!success) throw Error("Unable to encode glTF image");
            }
            if (embed_images && !encoded.empty()) {
                auto [index, offset, length] = write_to_buffer<uint8_t>(model, encoded);
                tg3_buffer_view view{};
                view.buffer = index;
                view.byte_offset = offset;
                view.byte_length = length;
                image.buffer_view = safe_cast<int>(model.buffer_views.size());
                model.buffer_views.push_back(view);
            } else if (!embed_images) {
                fs::path uri = limage.uri;
                if (!encoded.empty()) {
                    // Write a unique file next to the glTF file, never at the image's source.
                    const auto source = to_utf8(limage.uri);
                    uri = from_utf8(source.substr(source.find_last_of("/\\") + 1)).filename();
                    if (uri.empty()) {
                        uri = format("{}.png", model.images.size());
                    } else if (mime_type == "image/png") {
                        uri.replace_extension(".png");
                    }
                    const auto stem = to_utf8(uri.stem());
                    const auto extension = to_utf8(uri.extension());
                    for (size_t i = 1; !image_names.insert(to_lower(to_utf8(uri))).second; ++i) {
                        uri = from_utf8(format("{}_{}{}", stem, i, extension));
                    }
                    model.image_files.emplace_back(uri, std::move(encoded));
                }
                image.uri = model.string(encode_gltf_uri(to_utf8(uri)));
            }

            if (!limage.extensions.empty()) {
                image.ext = convert_extension_map(model, limage.extensions, options);
            }

            model.images.push_back(image);
        }
    }

    auto element_id_to_int = [](scene::ElementId id) -> int {
        if (id == scene::invalid_element) {
            return -1;
        } else {
            return static_cast<int>(id);
        }
    };
    if (options.export_materials) {
        for (const auto& lmat : lscene.materials) {
            tg3_material material{};
            material.name = model.string(lmat.name);
            material.double_sided = lmat.double_sided;

            std::copy_n(
                lmat.base_color_value.data(),
                4,
                material.pbr_metallic_roughness.base_color_factor);
            material.pbr_metallic_roughness.base_color_texture.index =
                element_id_to_int(lmat.base_color_texture.index);
            material.pbr_metallic_roughness.base_color_texture.tex_coord =
                lmat.base_color_texture.texcoord;

            std::copy_n(lmat.emissive_value.data(), 3, material.emissive_factor);
            material.emissive_texture.index = element_id_to_int(lmat.emissive_texture.index);
            material.emissive_texture.tex_coord = lmat.emissive_texture.texcoord;

            material.pbr_metallic_roughness.metallic_factor = lmat.metallic_value;
            material.pbr_metallic_roughness.roughness_factor = lmat.roughness_value;
            material.pbr_metallic_roughness.metallic_roughness_texture.index =
                element_id_to_int(lmat.metallic_roughness_texture.index);
            material.pbr_metallic_roughness.metallic_roughness_texture.tex_coord =
                lmat.metallic_roughness_texture.texcoord;

            material.normal_texture.index = element_id_to_int(lmat.normal_texture.index);
            material.normal_texture.tex_coord = lmat.normal_texture.texcoord;
            material.normal_texture.scale = lmat.normal_scale;

            material.occlusion_texture.index = element_id_to_int(lmat.occlusion_texture.index);
            material.occlusion_texture.tex_coord = lmat.occlusion_texture.texcoord;
            material.occlusion_texture.strength = lmat.occlusion_strength;

            material.alpha_cutoff = lmat.alpha_cutoff;
            material.alpha_mode = model.string([&](scene::MaterialExperimental::AlphaMode mode) {
                switch (mode) {
                case scene::MaterialExperimental::AlphaMode::Opaque: return "OPAQUE";
                case scene::MaterialExperimental::AlphaMode::Mask: return "MASK";
                case scene::MaterialExperimental::AlphaMode::Blend: return "BLEND";
                default:
                    if (!options.quiet) {
                        logger().warn("Invalid alpha mode");
                    }
                    return "";
                }
            }(lmat.alpha_mode));

            if (!lmat.extensions.empty()) {
                material.ext = convert_extension_map(model, lmat.extensions, options);
            }

            model.materials.push_back(material);
        }

        for (const auto& ltex : lscene.textures) {
            la_debug_assert(ltex.image != scene::invalid_element);
            tg3_texture texture{};
            texture.sampler = -1;
            texture.name = model.string(ltex.name);
            texture.source = static_cast<int>(ltex.image);

            if (!ltex.extensions.empty()) {
                texture.ext = convert_extension_map(model, ltex.extensions, options);
            }

            model.textures.push_back(texture);
        }
    }

    // TODO skeletons

    // TODO animations

    std::vector<int> node_indices(lscene.nodes.size(), invalid<int>());
    std::vector<int32_t> root_nodes;

    std::function<int(const scene::Node&)> visit_node;
    visit_node = [&](const scene::Node& lnode) -> int {
        auto node = make_gltf_node();
        node.name = model.string(lnode.name);

        if (!lnode.cameras.empty()) {
            node.camera = lagrange::safe_cast<int>(lnode.cameras.front());
            if (lnode.cameras.size() > 1) {
                if (!options.quiet) {
                    logger().warn("GLTF format only supports one camera per node");
                }
            }
        }

        if (!lnode.meshes.empty()) {
            // we treat multiple meshes in one lagrange node as one gltf mesh with multiple
            // primitives. they must reference at most one material.
            tg3_mesh mesh{};
            mesh.name = model.string(get_mesh_name(lscene.meshes[lnode.meshes.front().mesh]));
            std::vector<tg3_primitive> primitives;
            for (const auto& mesh_instance : lnode.meshes) {
                const auto& lmesh = lscene.meshes[mesh_instance.mesh];
                if (gltf_string(mesh.name) != get_mesh_name(lmesh)) {
                    mesh.name = {};
                }
                const auto& tmesh = ensure_triangulated(gltf_string(node.name), lmesh, options);
                tg3_primitive prim = create_gltf_primitive(model, tmesh, options);
                if (options.export_materials) {
                    la_runtime_assert(mesh_instance.materials.size() <= 1);
                    if (mesh_instance.materials.size() == 1) {
                        prim.material = lagrange::safe_cast<int>(mesh_instance.materials.front());
                    }
                }
                primitives.push_back(prim);
            }
            mesh.primitives = model.copy<tg3_primitive>(primitives);
            mesh.primitives_count = safe_cast<uint32_t>(primitives.size());
            int mesh_idx = lagrange::safe_cast<int>(model.meshes.size());
            model.meshes.push_back(mesh);
            node.mesh = mesh_idx;
        }

        if (!lnode.transform.matrix().isIdentity()) {
            std::copy_n(lnode.transform.data(), 16, node.matrix);
            node.has_matrix = 1;
        }

        if (!lnode.extensions.empty()) {
            node.ext = convert_extension_map(model, lnode.extensions, options);
        }

        int node_idx = lagrange::safe_cast<int>(model.nodes.size());
        model.nodes.push_back(node);

        std::vector<int32_t> children;
        for (const size_t lagrange_child_idx : lnode.children) {
            if (node_indices[lagrange_child_idx] != invalid<int>()) {
                // already visited
                children.push_back(node_indices[lagrange_child_idx]);
            } else {
                // visit child
                int child_idx = visit_node(lscene.nodes[lagrange_child_idx]);
                children.push_back(child_idx);
                node_indices[lagrange_child_idx] = child_idx;
            }
        }

        model.nodes[node_idx].children = model.copy<int32_t>(children);
        model.nodes[node_idx].children_count = safe_cast<uint32_t>(children.size());
        return node_idx;
    };
    auto visit_root = [&](scene::ElementId i, bool explicit_root) {
        if (node_indices[i] != invalid<int>()) {
            if (!options.quiet && explicit_root) {
                logger().warn(
                    "Node {} is a root node but has already been visited as a child node. "
                    "Skipping.",
                    i);
            }
            return;
        };

        const scene::Node& lnode = lscene.nodes[i];
        int lnode_idx = visit_node(lnode);
        root_nodes.push_back(int32_t(lnode_idx));

        node_indices[i] = lnode_idx;
    };
    if (lscene.root_nodes.empty()) {
        if (!options.quiet) {
            logger().warn(
                "Scene has no explicit root nodes. Visiting all non-child nodes and treating them "
                "as root nodes if they are not visited as children of other nodes.");
        }
        for (scene::ElementId i = 0; i < lscene.nodes.size(); ++i) {
            if (lscene.nodes[i].parent == scene::invalid_element) {
                visit_root(i, false);
            }
        }
    } else {
        for (auto i : lscene.root_nodes) {
            visit_root(i, true);
        }
    }
    scene.nodes = model.copy<int32_t>(root_nodes);
    scene.nodes_count = safe_cast<uint32_t>(root_nodes.size());

    return model;
}

template <typename Scalar, typename Index>
void save_scene_gltf(
    const fs::path& filename,
    const scene::Scene<Scalar, Index>& lscene,
    const SaveOptions& options)
{
    auto model = lagrange_scene_to_gltf_model<Scalar, Index>(
        lscene,
        options,
        effective_embed_images(options));
    save_gltf(filename, model, options);
}
template <typename Scalar, typename Index>
void save_scene_gltf(
    std::ostream& output_stream,
    const scene::Scene<Scalar, Index>& lscene,
    const SaveOptions& options)
{
    // Writing to a stream always embeds images (tinygltf cannot emit external
    // image files to a stream), so `uri` must always be dropped here.
    auto model =
        lagrange_scene_to_gltf_model<Scalar, Index>(lscene, options, /*embed_images=*/true);
    save_gltf(output_stream, model, options);
}

#define LA_X_save_scene_gltf(_, S, I)        \
    template LA_IO_API void save_scene_gltf( \
        const fs::path& filename,            \
        const scene::Scene<S, I>& scene,     \
        const SaveOptions& options);         \
    template LA_IO_API void save_scene_gltf( \
        std::ostream&,                       \
        const scene::Scene<S, I>& scene,     \
        const SaveOptions& options);
LA_SCENE_X(save_scene_gltf, 0);
#undef LA_X_save_scene_gltf

} // namespace lagrange::io
