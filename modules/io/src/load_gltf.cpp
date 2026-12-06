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
#include <lagrange/io/load_mesh_gltf.h>
#include <lagrange/io/load_scene_gltf.h>
#include <lagrange/io/load_simple_scene_gltf.h>

#include "gltf_utils.h"
#include "stitch_mesh.h"

// ====

#include <lagrange/AttributeValueType.h>
#include <lagrange/Logger.h>
#include <lagrange/SurfaceMeshTypes.h>
#include <lagrange/attribute_names.h>
#include <lagrange/combine_meshes.h>
#include <lagrange/internal/skinning.h>
#include <lagrange/scene/SceneTypes.h>
#include <lagrange/scene/SimpleSceneTypes.h>
#include <lagrange/scene/scene_utils.h>
#include <lagrange/scene/simple_scene_convert.h>
#include <lagrange/triangulate_polygonal_facets.h>
#include <lagrange/utils/Error.h>
#include <lagrange/utils/assert.h>
#include <lagrange/utils/fmt/format.h>
#include <lagrange/utils/safe_cast.h>
#include <lagrange/utils/strings.h>

#include <stb_image.h>
#include <Eigen/Geometry>

#include <istream>
#include <memory>
#include <numeric>
#include <optional>

namespace lagrange::io {
namespace {

scene::Value convert_value(const tg3_value& value)
{
    switch (value.type) {
    case TG3_VALUE_BOOL: return scene::Value(value.bool_val != 0);
    case TG3_VALUE_INT: return scene::Value(static_cast<int>(value.int_val));
    case TG3_VALUE_REAL: return scene::Value(value.real_val);
    case TG3_VALUE_STRING: return scene::Value(gltf_string(value.string_val));
    case TG3_VALUE_BINARY: {
        scene::Value::Buffer data(
            value.binary_val.data,
            value.binary_val.data + value.binary_val.count);
        return scene::Value(std::move(data));
    }
    case TG3_VALUE_ARRAY: {
        scene::Value::Array data;
        for (const auto& item : gltf_span(value.array_data, value.array_count))
            data.push_back(convert_value(item));
        return scene::Value(std::move(data));
    }
    case TG3_VALUE_OBJECT: {
        scene::Value::Object data;
        for (const auto& item : gltf_span(value.object_data, value.object_count))
            data.emplace(gltf_string(item.key), convert_value(item.value));
        return scene::Value(std::move(data));
    }
    default: return scene::Value();
    }
}

scene::Extensions convert_extension_map(const tg3_extras_ext& ext, const LoadOptions& options)
{
    scene::Extensions extensions;
    for (const auto& entry : gltf_span(ext.extensions, ext.extensions_count)) {
        const auto key = gltf_string(entry.name);
        auto value = convert_value(entry.value);
        bool converted = false;
        for (const auto* converter : options.extension_converters) {
            if (converter->can_read(key)) {
                extensions.user_data.emplace(key, converter->read(value));
                converted = true;
                break;
            }
        }
        if (!converted) extensions.data.emplace(key, std::move(value));
    }
    return extensions;
}

Eigen::Vector3f to_vec3(span<const double, 3> v)
{
    return Eigen::Vector3f(v[0], v[1], v[2]);
}
Eigen::Vector4f to_vec4(span<const double, 4> v)
{
    return Eigen::Vector4f(v[0], v[1], v[2], v[3]);
}

size_t get_num_channels(int type)
{
    switch (type) {
    case TG3_TYPE_SCALAR: return 1;
    case TG3_TYPE_VEC2: return 2;
    case TG3_TYPE_VEC3: return 3;
    case TG3_TYPE_VEC4: return 4;
    case TG3_TYPE_MAT2: return 4;
    case TG3_TYPE_MAT3: return 9;
    case TG3_TYPE_MAT4: return 16;
    }
    return invalid<size_t>();
}

const tg3_buffer_view& get_buffer_view(const tg3_model& model, const tg3_accessor& accessor)
{
    if (accessor.buffer_view < 0) {
        throw Error("glTF accessors without a buffer view are not supported");
    }
    return model.buffer_views[accessor.buffer_view];
}

template <typename Orig_t, typename Target_t>
std::vector<Target_t> load_buffer_data_internal(
    const tg3_model& model,
    const tg3_accessor& accessor)
{
    const tg3_buffer_view& buffer_view = get_buffer_view(model, accessor);
    const tg3_buffer& buffer = model.buffers[buffer_view.buffer];

    size_t size = get_num_channels(accessor.type);

    std::vector<Orig_t> data(accessor.count * size);

    const size_t start = accessor.byte_offset + buffer_view.byte_offset;
    if (buffer_view.byte_stride) {
        for (size_t i = 0; i < accessor.count; ++i) {
            size_t buf_idx = start + buffer_view.byte_stride * i;
            std::memcpy(&data.at(i * size), &buffer.data.data[buf_idx], size * sizeof(Orig_t));
        }
    } else if (accessor.count > 0) {
        std::memcpy(&data.at(0), &buffer.data.data[start], accessor.count * size * sizeof(Orig_t));
    }

    std::vector<Target_t> ret;
    std::transform(data.begin(), data.end(), std::back_inserter(ret), [&](Orig_t x) {
        if (accessor.normalized) {
            // If needed, convert normalized values into float or double. Details here:
            // https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html#animations
            switch (accessor.component_type) {
            case TG3_COMPONENT_TYPE_BYTE: return Target_t(std::max(x / 127.0, -1.0));
            case TG3_COMPONENT_TYPE_UNSIGNED_BYTE: return Target_t(x / 255.0);
            case TG3_COMPONENT_TYPE_SHORT: return Target_t(std::max(x / 32767.0, -1.0));
            case TG3_COMPONENT_TYPE_UNSIGNED_SHORT: return Target_t(x / 65535.0);
            default:
                la_runtime_assert(false, "Invalid normalized/component_type pair!");
                return Target_t(0); // happy compiler
            }
        } else {
            return Target_t(x);
        }
    });
    return ret;
}

///
/// Load accessor buffer data as a span of ValueType without any copy.
///
/// @tparam ValueType      The value type of the span.
/// @param model           The glTF model object.
/// @param accessor        The accessor object.
/// @param working_buffer  A working buffer to store the data if necessary.
///
/// @return A span of ValueType that points to the buffer data stored in the accessor.
///
template <typename ValueType>
span<const ValueType> load_buffer(
    const tg3_model& model,
    const tg3_accessor& accessor,
    std::vector<ValueType>& working_buffer)
{
    const tg3_buffer_view& buffer_view = get_buffer_view(model, accessor);
    const tg3_buffer& buffer = model.buffers[buffer_view.buffer];

    size_t num_channels = get_num_channels(accessor.type);
    if (num_channels == invalid<size_t>())
        throw Error(format("Unsupported accessor type {}", accessor.type));

    const size_t start = accessor.byte_offset + buffer_view.byte_offset;

    if (buffer_view.byte_stride != 0) {
        working_buffer.resize(accessor.count * num_channels);
        for (size_t i = 0; i < accessor.count; ++i) {
            size_t buf_idx = start + buffer_view.byte_stride * i;
            std::copy_n(
                reinterpret_cast<const ValueType*>(buffer.data.data + buf_idx),
                num_channels,
                working_buffer.data() + i * num_channels);
        }
        return {working_buffer.data(), working_buffer.size()};
    } else {
        return {
            reinterpret_cast<const ValueType*>(buffer.data.data + start),
            safe_cast<size_t>(accessor.count * num_channels)};
    }
}

template <typename T>
std::vector<T> load_buffer_data_as(const tg3_model& model, const tg3_accessor& accessor)
{
    // clang-format off
    switch (accessor.component_type) {
    case TG3_COMPONENT_TYPE_BYTE:
        return load_buffer_data_internal<char, T>(model, accessor);
    case TG3_COMPONENT_TYPE_UNSIGNED_BYTE:
        return load_buffer_data_internal<unsigned char, T>(model, accessor);
    case TG3_COMPONENT_TYPE_SHORT:
        return load_buffer_data_internal<short, T>(model, accessor);
    case TG3_COMPONENT_TYPE_UNSIGNED_SHORT:
        return load_buffer_data_internal<unsigned short, T>(model, accessor);
    case TG3_COMPONENT_TYPE_INT:
        return load_buffer_data_internal<int, T>(model, accessor);
    case TG3_COMPONENT_TYPE_UNSIGNED_INT:
        return load_buffer_data_internal<unsigned int, T>(model, accessor);
    case TG3_COMPONENT_TYPE_FLOAT:
        return load_buffer_data_internal<float, T>(model, accessor);
    case TG3_COMPONENT_TYPE_DOUBLE:
        return load_buffer_data_internal<double, T>(model, accessor);
    default:
        throw std::runtime_error("Unexpected component type");
    }
    // clang-format on
    return std::vector<T>(); // make compiler happy
}

// =====================================

tinygltf3::Model load_tinygltf(std::istream& input_stream)
{
    const std::string data{
        std::istreambuf_iterator<char>(input_stream),
        std::istreambuf_iterator<char>()};
    return parse_gltf({reinterpret_cast<const uint8_t*>(data.data()), data.size()}, {});
}

tinygltf3::Model load_tinygltf(const fs::path& filename)
{
    return parse_gltf(read_binary_file(filename), filename.parent_path());
}

///
/// Convert a tinygltf accessor to a lagrange mesh attribute.
///
/// @tparam ValueType   The desired attribute value type.
/// @tparam Scalar      The mesh scalar type.
/// @tparam Index       The mesh index type.
///
/// @param model        The gltf model object.
/// @param accessor     The gltf accessor object.
/// @param name         The attribute name.
/// @param target_usage The target attribute usage if any.
/// @param mesh         The lagrange mesh.
///
template <typename ValueType, typename Scalar, typename Index>
void accessor_to_attribute_internal(
    const tg3_model& model,
    const tg3_accessor& accessor,
    std::string_view name,
    std::optional<AttributeUsage> target_usage,
    SurfaceMesh<Scalar, Index>& mesh)
{
    std::vector<ValueType> working_buffer;
    span<const ValueType> data = load_buffer<ValueType>(model, accessor, working_buffer);
    Index num_channels = static_cast<Index>(get_num_channels(accessor.type));
    AttributeElement element = AttributeElement::Vertex;
    AttributeUsage usage = AttributeUsage::Scalar;

    if (accessor.count == mesh.get_num_vertices()) {
        element = AttributeElement::Vertex;
    } else if (accessor.count == mesh.get_num_facets()) {
        element = AttributeElement::Facet;
    } else {
        logger().error(
            "Unknown mesh property {}! Has {} values, but mesh has {} vertices and {} facets",
            name,
            accessor.count,
            mesh.get_num_vertices(),
            mesh.get_num_facets());
        return;
    }

    if (target_usage.has_value()) {
        usage = target_usage.value();
    } else {
        switch (accessor.type) {
        case TG3_TYPE_SCALAR: usage = AttributeUsage::Scalar; break;
        case TG3_TYPE_VEC2: [[fallthrough]];
        case TG3_TYPE_VEC3: [[fallthrough]];
        case TG3_TYPE_VEC4: [[fallthrough]];
        case TG3_TYPE_VECTOR: usage = AttributeUsage::Vector; break;
        case TG3_TYPE_MAT2: [[fallthrough]];
        case TG3_TYPE_MAT3: [[fallthrough]];
        case TG3_TYPE_MAT4: [[fallthrough]];
        case TG3_TYPE_MATRIX:
            // Matrices are flattened as vectors for now.
            usage = AttributeUsage::Vector;
            break;
        default:
            logger().error(
                "Unknown mesh property {}! Accessor type not supported: {}",
                name,
                accessor.type);
            return;
        }
    }

    mesh.template create_attribute<ValueType>(name, element, usage, num_channels, data);
}

///
/// Convert a tinygltf accessor to a lagrange mesh attribute.
///
/// The attribute value type will be deduced from the accessor component type.
/// If target usage is not specified, it will be deduced from the accessor type.
///
/// @tparam Scalar      The mesh scalar type.
/// @tparam Index       The mesh index type.
///
/// @param model        The gltf model object.
/// @param accessor     The gltf accessor object.
/// @param name         The attribute name.
/// @param target_usage The target attribute usage if any.
/// @param mesh         The lagrange mesh.
///
template <typename Scalar, typename Index>
void accessor_to_attribute(
    const tg3_model& model,
    const tg3_accessor& accessor,
    std::string_view name,
    std::optional<AttributeUsage> target_usage,
    SurfaceMesh<Scalar, Index>& mesh)
{
    switch (accessor.component_type) {
    case TG3_COMPONENT_TYPE_BYTE:
        accessor_to_attribute_internal<int8_t>(model, accessor, name, target_usage, mesh);
        break;
    case TG3_COMPONENT_TYPE_UNSIGNED_BYTE:
        accessor_to_attribute_internal<uint8_t>(model, accessor, name, target_usage, mesh);
        break;
    case TG3_COMPONENT_TYPE_SHORT:
        accessor_to_attribute_internal<int16_t>(model, accessor, name, target_usage, mesh);
        break;
    case TG3_COMPONENT_TYPE_UNSIGNED_SHORT:
        accessor_to_attribute_internal<uint16_t>(model, accessor, name, target_usage, mesh);
        break;
    case TG3_COMPONENT_TYPE_INT:
        accessor_to_attribute_internal<int32_t>(model, accessor, name, target_usage, mesh);
        break;
    case TG3_COMPONENT_TYPE_UNSIGNED_INT:
        accessor_to_attribute_internal<uint32_t>(model, accessor, name, target_usage, mesh);
        break;
    case TG3_COMPONENT_TYPE_FLOAT:
        accessor_to_attribute_internal<float>(model, accessor, name, target_usage, mesh);
        break;
    case TG3_COMPONENT_TYPE_DOUBLE:
        accessor_to_attribute_internal<double>(model, accessor, name, target_usage, mesh);
        break;
    default:
        logger().warn(
            "Unsupported component type {} for accessor {}",
            accessor.component_type,
            name);
    }
}

template <typename MeshType>
MeshType convert_tinygltf_primitive_to_lagrange_mesh(
    const tg3_model& model,
    const tg3_primitive& primitive,
    const LoadOptions& options)
{
    using Index = typename MeshType::Index;
    using Scalar = typename MeshType::Scalar;

    // each gltf mesh is made of one or more primitives.
    // Different primitives can reference different materials and data buffers.

    MeshType lmesh;
    if (primitive.mode != TG3_MODE_TRIANGLES) {
        if (!options.quiet) {
            logger().warn(
                "Skipping non-triangle primitive with mode {}. Empty mesh will be created for this "
                "primitive.",
                primitive.mode);
        }
        return lmesh;
    }

    // read vertices
    const auto attributes = gltf_span(primitive.attributes, primitive.attributes_count);
    auto it = std::find_if(attributes.begin(), attributes.end(), [](const auto& item) {
        return tg3_str_equals_cstr(item.key, "POSITION");
    });
    la_runtime_assert(it != attributes.end(), "missing positions");
    {
        const tg3_accessor& accessor = model.accessors[it->value];
        const size_t num_vertices = accessor.count;
        la_debug_assert(accessor.type == TG3_TYPE_VEC3);
        std::vector<Scalar> coords = load_buffer_data_as<Scalar>(model, accessor);
        lmesh.add_vertices(Index(num_vertices), coords);
    }

    // read faces; non-indexed primitives use consecutive vertices
    {
        std::vector<Index> indices;
        if (primitive.indices >= 0) {
            const tg3_accessor& accessor = model.accessors[primitive.indices];
            la_debug_assert(accessor.type == TG3_TYPE_SCALAR);
            indices = load_buffer_data_as<Index>(model, accessor);
        } else {
            indices.resize(lmesh.get_num_vertices());
            std::iota(indices.begin(), indices.end(), Index(0));
        }
        if (indices.size() % 3 != 0) throw Error("glTF triangle primitive has a partial triangle");
        lmesh.add_triangles(Index(indices.size() / 3), indices);
    }

    // read other attributes
    bool has_other_attributes = false;
    for (const auto& attribute : attributes) {
        if (starts_with(gltf_string(attribute.key), "POSITION")) continue; // already done
        has_other_attributes = true;

        const tg3_accessor& accessor = model.accessors[attribute.value];

        const std::string& name = gltf_string(attribute.key);
        std::string name_lowercase = gltf_string(attribute.key);
        std::transform(
            name_lowercase.begin(),
            name_lowercase.end(),
            name_lowercase.begin(),
            [](unsigned char c) { return std::tolower(c); });

        // https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html#meshes
        if (starts_with(name, "NORMAL") && options.load_normals) {
            accessor_to_attribute(model, accessor, name_lowercase, AttributeUsage::Normal, lmesh);
        } else if (starts_with(name, "TANGENT") && options.load_tangents) {
            accessor_to_attribute(model, accessor, name_lowercase, AttributeUsage::Tangent, lmesh);
        } else if (starts_with(name, "COLOR") && options.load_vertex_colors) {
            accessor_to_attribute(model, accessor, name_lowercase, AttributeUsage::Color, lmesh);
        } else if (starts_with(name, "JOINTS") && options.load_weights) {
            la_runtime_assert(accessor.type == TG3_TYPE_VEC4);
            la_runtime_assert(
                accessor.component_type == TG3_COMPONENT_TYPE_UNSIGNED_BYTE ||
                accessor.component_type == TG3_COMPONENT_TYPE_UNSIGNED_SHORT);
            accessor_to_attribute(model, accessor, name_lowercase, AttributeUsage::Vector, lmesh);
        } else if (starts_with(name, "WEIGHTS") && options.load_weights) {
            la_runtime_assert(accessor.type == TG3_TYPE_VEC4);
            la_runtime_assert(
                accessor.component_type == TG3_COMPONENT_TYPE_FLOAT ||
                accessor.component_type == TG3_COMPONENT_TYPE_UNSIGNED_BYTE ||
                accessor.component_type == TG3_COMPONENT_TYPE_UNSIGNED_SHORT);
            accessor_to_attribute(model, accessor, name_lowercase, AttributeUsage::Vector, lmesh);
        } else if (starts_with(name, "TEXCOORD") && options.load_uvs) {
            accessor_to_attribute(model, accessor, name_lowercase, AttributeUsage::UV, lmesh);
        } else {
            accessor_to_attribute(model, accessor, name_lowercase, {}, lmesh);
        }
    }
    // for future reference, material is here. No need in this function.
    // const tg3_material& mat = model.materials[primitive.material];

    // convert texture coordinates from st to uv
    scene::utils::convert_texcoord_uv_st(lmesh);

    if (options.stitch_vertices) {
        stitch_mesh(lmesh);
    } else if (!options.quiet && has_other_attributes) {
        logger().warn(
            "Loading a glTF mesh with attributes without stitching vertices may produce duplicated "
            "vertices along mesh seams, creating disconnected components. Consider setting "
            "'stitch_vertices' to true, or silence this warning by setting 'quiet' to true.");
    }
    if (options.triangulate) {
        triangulate_polygonal_facets(lmesh);
    }

    return lmesh;
}

template <typename Scalar>
Eigen::Transform<Scalar, 3, 2> get_node_transform(const tg3_node& node)
{
    using AffineTransform = Eigen::Transform<Scalar, 3, 2>;
    AffineTransform t;
    if (node.has_matrix) {
        for (size_t i = 0; i < 16; ++i) {
            t.data()[i] = Scalar(node.matrix[i]);
        }
    } else {
        const Eigen::Translation<Scalar, 3> translation(
            Scalar(node.translation[0]),
            Scalar(node.translation[1]),
            Scalar(node.translation[2]));
        const Eigen::Quaternion<Scalar> rotation(
            Scalar(node.rotation[3]),
            Scalar(node.rotation[0]),
            Scalar(node.rotation[1]),
            Scalar(node.rotation[2]));
        const auto scale =
            Eigen::Scaling(Scalar(node.scale[0]), Scalar(node.scale[1]), Scalar(node.scale[2]));
        t = translation * rotation * scale;
    }
    return t;
}

template <typename SceneType>
SceneType load_simple_scene_gltf(const tg3_model& model, const LoadOptions& options)
{
    using MeshType = typename SceneType::MeshType;
    using Scalar = typename MeshType::Scalar;
    using Index = typename MeshType::Index;
    using AffineTransform = typename SceneType::AffineTransform;

    // TODO: handle 2d SimpleScene

    SceneType lscene;

    for (const tg3_mesh& mesh : gltf_span(model.meshes, model.meshes_count)) {
        // By adding in the same order, we can assume that tinygltf's indexing is the same
        // as in the lagrange scene. We use this later.
        std::vector<MeshType> lmeshes;
        for (const tg3_primitive& prim : gltf_span(mesh.primitives, mesh.primitives_count)) {
            lmeshes.push_back(
                convert_tinygltf_primitive_to_lagrange_mesh<MeshType>(model, prim, options));
        }
        if (!lmeshes.empty()) {
            if (lmeshes.size() == 1) {
                lscene.add_mesh(lmeshes.front());
            } else {
                constexpr bool preserve_attributes = true;
                lscene.add_mesh(
                    lagrange::combine_meshes<typename MeshType::Scalar, typename MeshType::Index>(
                        lmeshes,
                        preserve_attributes));
            }
            if (mesh.name.len != 0) {
                lscene.ref_mesh(lscene.get_num_meshes() - 1)
                    .create_metadata(AttributeName::name, gltf_string(mesh.name));
            }
        }
    }

    std::function<void(const tg3_node&, const AffineTransform&)> visit_node;
    visit_node = [&](const tg3_node& node, const AffineTransform& parent_transform) -> void {
        AffineTransform node_transform = AffineTransform::Identity();
        if constexpr (SceneType::Dim == 3) {
            node_transform = get_node_transform<Scalar>(node);
        } else {
            // TODO: convert 3d transforms into 2d
            logger().warn("Ignoring 3d node transform while loading 2d scene");
        }

        AffineTransform global_transform = parent_transform * node_transform;
        if (node.mesh != -1) {
            lscene.add_instance({Index(node.mesh), global_transform});
        }

        for (int child_idx : gltf_span(node.children, node.children_count)) {
            visit_node(model.nodes[child_idx], global_transform);
        }
    };

    if ((model.scenes_count == 0)) {
        logger().warn("glTF does not contain any scene.");
    } else {
        int scene_id = model.default_scene;
        if (scene_id < 0) {
            logger().warn("No default scene selected. Using the first available scene.");
            scene_id = 0;
        }
        for (int node_idx :
             gltf_span(model.scenes[scene_id].nodes, model.scenes[scene_id].nodes_count)) {
            AffineTransform root_transform = AffineTransform::Identity();
            visit_node(model.nodes[node_idx], root_transform);
        }
    }

    return lscene;
}

template <typename SceneType>
SceneType
load_scene_gltf(const tg3_model& model, const LoadOptions& options, const fs::path& base_dir = {})
{
    SceneType lscene;
    using MeshType = typename SceneType::MeshType;

    // saves the number of primitives for each mesh. Sums up to the current one.
    // E.g. if the model has 4 meshes with 2 prims each, this vector will be [0, 2, 4, 6].
    // This is used later to find mesh index in the nodes.
    std::vector<size_t> primitive_count;
    size_t primitive_count_tmp = 0;

    for (const tg3_mesh& mesh : gltf_span(model.meshes, model.meshes_count)) {
        for (const tg3_primitive& primitive : gltf_span(mesh.primitives, mesh.primitives_count)) {
            auto lmesh =
                convert_tinygltf_primitive_to_lagrange_mesh<MeshType>(model, primitive, options);
            if (mesh.name.len != 0) {
                lmesh.create_metadata(AttributeName::name, gltf_string(mesh.name));
            }
            lscene.add(std::move(lmesh));
        }
        primitive_count.push_back(primitive_count_tmp);
        primitive_count_tmp += mesh.primitives_count;
    }

    auto convert_map_mode = [](int mode) -> scene::Texture::WrapMode {
        switch (mode) {
        case TG3_TEXTURE_WRAP_REPEAT: return scene::Texture::WrapMode::Wrap;
        case TG3_TEXTURE_WRAP_CLAMP_TO_EDGE: return scene::Texture::WrapMode::Clamp;
        case TG3_TEXTURE_WRAP_MIRRORED_REPEAT: return scene::Texture::WrapMode::Mirror;
        default: return scene::Texture::WrapMode::Wrap;
        }
    };
    for (const tg3_texture& texture : gltf_span(model.textures, model.textures_count)) {
        scene::Texture ltex;
        ltex.image = texture.source;
        if (texture.sampler >= 0) {
            const tg3_sampler& sampler = model.samplers[texture.sampler];
            ltex.mag_filter = scene::Texture::TextureFilter{sampler.mag_filter};
            ltex.min_filter = scene::Texture::TextureFilter{sampler.min_filter};
            ltex.wrap_u = convert_map_mode(sampler.wrap_s);
            ltex.wrap_v = convert_map_mode(sampler.wrap_t);
        }
        lscene.add(std::move(ltex));
    }

    for (const tg3_material& material : gltf_span(model.materials, model.materials_count)) {
        scene::MaterialExperimental lmat;
        lmat.name = gltf_string(material.name);
        lmat.double_sided = material.double_sided;

        lmat.base_color_value = to_vec4(material.pbr_metallic_roughness.base_color_factor);
        lmat.base_color_texture.index = material.pbr_metallic_roughness.base_color_texture.index;
        lmat.base_color_texture.texcoord =
            material.pbr_metallic_roughness.base_color_texture.tex_coord;

        lmat.emissive_value = to_vec3(material.emissive_factor);
        lmat.emissive_texture.index = material.emissive_texture.index;
        lmat.emissive_texture.texcoord = material.emissive_texture.tex_coord;

        lmat.metallic_value = material.pbr_metallic_roughness.metallic_factor;
        lmat.roughness_value = material.pbr_metallic_roughness.roughness_factor;
        lmat.metallic_roughness_texture.index =
            material.pbr_metallic_roughness.metallic_roughness_texture.index;
        lmat.metallic_roughness_texture.texcoord =
            material.pbr_metallic_roughness.metallic_roughness_texture.tex_coord;

        lmat.normal_texture.index = material.normal_texture.index;
        lmat.normal_texture.texcoord = material.normal_texture.tex_coord;
        lmat.normal_scale = material.normal_texture.scale;

        lmat.occlusion_texture.index = material.occlusion_texture.index;
        lmat.occlusion_texture.texcoord = material.occlusion_texture.tex_coord;
        lmat.occlusion_strength = material.occlusion_texture.strength;

        lmat.alpha_cutoff = material.alpha_cutoff;
        if (tg3_str_equals_cstr(material.alpha_mode, "OPAQUE")) {
            lmat.alpha_mode = scene::MaterialExperimental::AlphaMode::Opaque;
        } else if (tg3_str_equals_cstr(material.alpha_mode, "MASK")) {
            lmat.alpha_mode = scene::MaterialExperimental::AlphaMode::Mask;
        } else if (tg3_str_equals_cstr(material.alpha_mode, "BLEND")) {
            lmat.alpha_mode = scene::MaterialExperimental::AlphaMode::Blend;
        }

        if (material.ext.extensions_count != 0) {
            lmat.extensions = convert_extension_map(material.ext, options);
        }

        lscene.add(lmat);
    }
    for (const tg3_animation& animation : gltf_span(model.animations, model.animations_count)) {
        scene::Animation lanim;
        lanim.name = gltf_string(animation.name);
        // TODO

        if (animation.ext.extensions_count != 0) {
            lanim.extensions = convert_extension_map(animation.ext, options);
        }

        lscene.add(lanim);
    }
    for (const auto& image : gltf_span(model.images, model.images_count)) {
        scene::ImageExperimental limage;
        limage.name = gltf_string(image.name);
        if (image.uri.len && !tg3_is_data_uri(image.uri.data, image.uri.len))
            limage.uri = decode_gltf_uri(gltf_string(image.uri));
        auto bytes = read_gltf_image(model, image, base_dir);
        int width, height, channels;
        const int size = safe_cast<int>(bytes.size());
        const bool sixteen_bits = stbi_is_16_bit_from_memory(bytes.data(), size) != 0;
        void* pixels =
            sixteen_bits
                ? static_cast<void*>(
                      stbi_load_16_from_memory(bytes.data(), size, &width, &height, &channels, 4))
                : static_cast<void*>(
                      stbi_load_from_memory(bytes.data(), size, &width, &height, &channels, 4));
        std::unique_ptr<void, decltype(&stbi_image_free)> owner(pixels, stbi_image_free);
        if (!pixels) throw Error(format("Unable to decode glTF image: {}", stbi_failure_reason()));
        auto& buffer = limage.image;
        buffer.width = width;
        buffer.height = height;
        buffer.num_channels = 4;
        buffer.element_type =
            sixteen_bits ? AttributeValueType::e_uint16_t : AttributeValueType::e_uint8_t;
        const auto* begin = static_cast<const unsigned char*>(pixels);
        buffer.data.assign(begin, begin + size_t(width) * height * 4 * (sixteen_bits ? 2 : 1));
        lscene.add(std::move(limage));
    }

    for (const tg3_light& light : gltf_span(model.lights, model.lights_count)) {
        // note that this is not part of the gltf official spec, it is an extension.
        // https://github.com/KhronosGroup/glTF/blob/main/extensions/2.0/Khronos/KHR_lights_punctual/README.md
        scene::Light llight;
        llight.name = gltf_string(light.name);
        Eigen::Vector3f color;
        color << light.color[0], light.color[1], light.color[2];
        llight.color_diffuse = color;
        llight.color_ambient = color;
        llight.color_specular = color;
        llight.intensity = light.intensity;
        llight.range = light.range;
        if (tg3_str_equals_cstr(light.type, "directional")) {
            llight.type = scene::Light::Type::Directional;
        } else if (tg3_str_equals_cstr(light.type, "point")) {
            llight.type = scene::Light::Type::Point;
        } else if (tg3_str_equals_cstr(light.type, "spot")) {
            llight.type = scene::Light::Type::Spot;
            llight.angle_inner_cone = light.spot.inner_cone_angle;
            llight.angle_outer_cone = light.spot.outer_cone_angle;
        } else {
            llight.type = scene::Light::Type::Undefined;
        }
        // this extension does not define ambient or area lights.

        if (light.ext.extensions_count != 0) {
            llight.extensions = convert_extension_map(light.ext, options);
        }

        lscene.add(llight);
    }

    for (const tg3_camera& camera : gltf_span(model.cameras, model.cameras_count)) {
        scene::Camera lcam;
        lcam.name = gltf_string(camera.name);
        if (tg3_str_equals_cstr(camera.type, "perspective")) {
            lcam.type = scene::Camera::Type::Perspective;
            lcam.aspect_ratio = camera.perspective.aspect_ratio;
            lcam.set_horizontal_fov_from_vertical_fov(camera.perspective.yfov);
            lcam.near_plane = camera.perspective.znear;
            if (camera.perspective.zfar > 0) {
                lcam.far_plane = camera.perspective.zfar;
            }
        } else {
            lcam.type = scene::Camera::Type::Orthographic;
            lcam.near_plane = camera.orthographic.znear;
            lcam.far_plane = camera.orthographic.zfar;
            lcam.aspect_ratio = camera.orthographic.xmag / camera.orthographic.ymag;
            lcam.orthographic_width = camera.orthographic.xmag;
            lcam.horizontal_fov = 0.f;
        }
        // gltf camera does not specify a position, so we leave them to default.

        if (camera.ext.extensions_count != 0) {
            lcam.extensions = convert_extension_map(camera.ext, options);
        }

        lscene.add(lcam);
    }
    // TODO model.skins ?

    std::function<size_t(const tg3_node&, size_t parent_idx)> create_node;
    create_node = [&](const tg3_node& node, size_t parent_idx) -> size_t {
        size_t lnode_idx = lscene.add(scene::Node());
        auto& lnode = lscene.nodes.back();

        lnode.name = gltf_string(node.name);
        lnode.transform = get_node_transform<float>(node);
        lnode.parent = parent_idx;

        if (node.camera >= 0) lnode.cameras.push_back(node.camera);
        if (node.mesh >= 0) {
            const tg3_mesh& mesh = model.meshes[node.mesh];
            for (size_t i = 0; i < mesh.primitives_count; ++i) {
                size_t mesh_idx = primitive_count[node.mesh] + i;
                int material_idx = mesh.primitives[i].material;
                if (material_idx < -1 || material_idx >= static_cast<int>(model.materials_count)) {
                    if (!options.quiet) {
                        logger().warn(
                            "Mesh {} primitive {} references material {} which is out of range. "
                            "Ignoring material.",
                            node.mesh,
                            i,
                            material_idx);
                    }
                    material_idx = -1;
                }
                if (material_idx == -1) {
                    lnode.meshes.push_back({mesh_idx, {}});
                } else {
                    size_t mat_idx = static_cast<size_t>(material_idx);
                    lnode.meshes.push_back({mesh_idx, {mat_idx}});
                }
            }
        }
        if (node.ext.extensions_count != 0) {
            lnode.extensions = convert_extension_map(node.ext, options);
        }

        // TODO handle skin property

        size_t children_count = node.children_count;
        lnode.children.resize(children_count);
        for (size_t i = 0; i < children_count; ++i) {
            int child_idx = node.children[i];
            lnode.children[i] = create_node(model.nodes[child_idx], lnode_idx);
        }
        return lnode_idx;
    };

    if ((model.scenes_count == 0)) {
        logger().warn("glTF does not contain any scene.");
    } else {
        int scene_id = model.default_scene;
        if (scene_id < 0) {
            logger().warn("No default scene selected. Using the first available scene.");
            scene_id = 0;
        }

        const tg3_scene& scene = model.scenes[scene_id];

        // we still traverse the hierarchy rather than copying the list of node for 2 reasons:
        // 1. we need to set the node's parent index
        // 2. we only traverse the hierarchy of the selected scene
        lscene.nodes.reserve(model.nodes_count);
        for (int lnode_idx : gltf_span(scene.nodes, scene.nodes_count)) {
            size_t root_index = create_node(model.nodes[lnode_idx], lagrange::invalid<size_t>());
            lscene.root_nodes.push_back(root_index);
        }

        if (scene.ext.extensions_count != 0) {
            lscene.extensions = convert_extension_map(scene.ext, options);
        }
    }

    // also add the model extensions to the scene
    if (model.ext.extensions_count != 0) {
        auto extensions = convert_extension_map(model.ext, options);
        lscene.extensions.data.insert(extensions.data.begin(), extensions.data.end());
        lscene.extensions.user_data.insert(
            extensions.user_data.begin(),
            extensions.user_data.end());
    }

    return lscene;
}

} // namespace

// =====================================
// load_mesh_gltf.h
// =====================================
template <typename MeshType>
MeshType load_mesh_gltf(std::istream& input_stream, const LoadOptions& options)
{
    using Scalar = typename MeshType::Scalar;
    using Index = typename MeshType::Index;
    using SceneType = scene::SimpleScene<Scalar, Index, 3u>; // glTF only supports 3d meshes
    return scene::simple_scene_to_mesh(load_simple_scene_gltf<SceneType>(input_stream, options));
}

template <typename MeshType>
MeshType load_mesh_gltf(const fs::path& filename, const LoadOptions& options)
{
    using Scalar = typename MeshType::Scalar;
    using Index = typename MeshType::Index;
    using SceneType = scene::SimpleScene<Scalar, Index, 3u>; // glTF only supports 3d meshes
    return scene::simple_scene_to_mesh(load_simple_scene_gltf<SceneType>(filename, options));
}

// =====================================
// load_simple_scene_gltf.h
// =====================================
template <typename SceneType>
SceneType load_simple_scene_gltf(const fs::path& filename, const LoadOptions& options)
{
    auto model = load_tinygltf(filename);
    return load_simple_scene_gltf<SceneType>(*model.get(), options);
}
template <typename SceneType>
SceneType load_simple_scene_gltf(std::istream& input_stream, const LoadOptions& options)
{
    auto model = load_tinygltf(input_stream);
    return load_simple_scene_gltf<SceneType>(*model.get(), options);
}

// =====================================
// load_scene_gltf.h
// =====================================
template <typename SceneType>
SceneType load_scene_gltf(const fs::path& filename, const LoadOptions& options)
{
    auto model = load_tinygltf(filename);
    return load_scene_gltf<SceneType>(*model.get(), options, filename.parent_path());
}
template <typename SceneType>
SceneType load_scene_gltf(std::istream& input_stream, const LoadOptions& options)
{
    auto model = load_tinygltf(input_stream);
    return load_scene_gltf<SceneType>(*model.get(), options);
}

// =====================================
// explicit template instantiations
// =====================================

#define LA_X_load_mesh_gltf(_, S, I)                                                          \
    template LA_IO_API SurfaceMesh<S, I> load_mesh_gltf(const fs::path&, const LoadOptions&); \
    template LA_IO_API SurfaceMesh<S, I> load_mesh_gltf(std::istream&, const LoadOptions&);
LA_SURFACE_MESH_X(load_mesh_gltf, 0);
#undef LA_X_load_mesh_gltf

#define LA_X_load_simple_scene_gltf(_, S, I, D)                            \
    template LA_IO_API scene::SimpleScene<S, I, D> load_simple_scene_gltf( \
        const fs::path& filename,                                          \
        const LoadOptions& options);                                       \
    template LA_IO_API scene::SimpleScene<S, I, D> load_simple_scene_gltf( \
        std::istream& input_stream,                                        \
        const LoadOptions& options);
LA_SIMPLE_SCENE_X(load_simple_scene_gltf, 0);
#undef LA_X_load_simple_scene_gltf

#define LA_X_load_scene_gltf(_, S, I)                      \
    template LA_IO_API scene::Scene<S, I> load_scene_gltf( \
        const fs::path& filename,                          \
        const LoadOptions& options);                       \
    template LA_IO_API scene::Scene<S, I> load_scene_gltf( \
        std::istream& input_stream,                        \
        const LoadOptions& options);
LA_SCENE_X(load_scene_gltf, 0);
#undef LA_X_load_scene_gltf

} // namespace lagrange::io
