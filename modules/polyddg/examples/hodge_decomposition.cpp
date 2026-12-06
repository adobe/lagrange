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
#include <lagrange/Logger.h>
#include <lagrange/SurfaceMesh.h>
#include <lagrange/internal/constants.h>
#include <lagrange/internal/find_attribute_utils.h>
#include <lagrange/io/load_mesh.h>
#include <lagrange/polyddg/DifferentialOperators.h>
#include <lagrange/polyddg/compute_smooth_direction_field.h>
#include <lagrange/polyddg/hodge_decomposition.h>
#include <lagrange/polyscope/register_mesh.h>
#include <lagrange/triangulate_polygonal_facets.h>
#include <lagrange/utils/assert.h>
#include <lagrange/views.h>

// clang-format off
#include <lagrange/utils/warnoff.h>
#include <polyscope/polyscope.h>
#include <polyscope/view.h>
#include <lagrange/utils/warnon.h>
// clang-format on

#include <CLI/CLI.hpp>
#include <Eigen/Core>

#include <cmath>
#include <cstdint>
#include <random>
#include <string>
#include <string_view>

/**
 * Visualize Helmholtz-Hodge decomposition of a smooth or random vector field.
 *
 * Computes a smooth direction field on a triangle mesh using the polyddg module,
 * or samples independent random unit tangent vectors with a fixed seed,
 * then decomposes it into exact (curl-free), co-exact (divergence-free), and
 * harmonic components. All four fields are displayed side-by-side with Polyscope.
 *
 * Usage:
 *     hodge_decomposition input_mesh.obj [--random]
 */
int main(int argc, char** argv)
{
    using Scalar = double;
    using Index = uint32_t;
    using SurfaceMesh = lagrange::SurfaceMesh<Scalar, Index>;
    using MatrixX3 = Eigen::Matrix<Scalar, Eigen::Dynamic, 3, Eigen::RowMajor>;
    using MatrixX2 = Eigen::Matrix<Scalar, Eigen::Dynamic, 2, Eigen::RowMajor>;

    struct
    {
        std::string input;
        int nrosy = 1;
        bool random = false;
        bool headless = false;
    } args;

    CLI::App app{
        "Visualize the Helmholtz-Hodge decomposition of a smooth or random direction field."};
    app.add_option("input", args.input, "Input closed, connected surface mesh.")
        ->required()
        ->check(CLI::ExistingFile);
    app.add_option("--nrosy", args.nrosy, "N-rosy symmetry order of the direction field.")
        ->check(CLI::Range(1, 255))
        ->capture_default_str();
    app.add_flag(
        "--random",
        args.random,
        "Use reproducible random unit tangent vectors instead of a smooth direction field.");
    app.add_flag(
        "--headless",
        args.headless,
        "Use Polyscope's mock backend without opening a window.");
    CLI11_PARSE(app, argc, argv)

    // Load mesh.
    auto mesh = lagrange::io::load_mesh<SurfaceMesh>(args.input);
    lagrange::triangulate_polygonal_facets(mesh);
    mesh.initialize_edges();
    la_runtime_assert(mesh.get_num_vertices() > 0, "Input mesh is empty.");
    lagrange::logger().info(
        "Loaded mesh: {} vertices, {} facets",
        mesh.get_num_vertices(),
        mesh.get_num_facets());

    lagrange::polyddg::DifferentialOperators<Scalar, Index> ops(mesh);
    lagrange::AttributeId field_id;
    if (args.random) {
        field_id = lagrange::internal::find_or_create_attribute<Scalar>(
            mesh,
            "@random_direction_field",
            lagrange::AttributeElement::Vertex,
            lagrange::AttributeUsage::Vector,
            3,
            lagrange::internal::ResetToDefault::No);
        auto field = lagrange::attribute_matrix_ref<Scalar>(mesh, field_id);
        std::mt19937 gen;
        std::uniform_real_distribution<Scalar> angle(0, 2 * lagrange::internal::pi);
        for (Index v = 0; v < mesh.get_num_vertices(); ++v) {
            const Scalar theta = angle(gen);
            const auto basis = ops.vertex_basis(v);
            field.row(v) =
                (std::cos(theta) * basis.col(0) + std::sin(theta) * basis.col(1)).transpose();
        }
        lagrange::logger().info("Generated random direction field");
    } else {
        lagrange::polyddg::SmoothDirectionFieldOptions field_options;
        field_options.nrosy = static_cast<uint8_t>(args.nrosy);
        field_id = lagrange::polyddg::compute_smooth_direction_field(mesh, ops, field_options);
        lagrange::logger().info("Computed smooth direction field");
    }

    // Hodge decomposition.
    lagrange::polyddg::HodgeDecompositionOptions hodge_options;
    hodge_options.input_attribute = mesh.get_attribute_name(field_id);
    hodge_options.nrosy = static_cast<uint8_t>(args.nrosy);
    const auto result =
        lagrange::polyddg::hodge_decomposition_vector_field(mesh, ops, hodge_options);
    lagrange::logger().info("Computed Hodge decomposition");

    // Extract data: per-vertex 3D vector attributes as (nv, 3) matrices.
    const auto input = lagrange::attribute_matrix_view<Scalar>(mesh, field_id);
    const auto exact = lagrange::attribute_matrix_view<Scalar>(mesh, result.exact_id);
    const auto coexact = lagrange::attribute_matrix_view<Scalar>(mesh, result.coexact_id);
    const auto harmonic = lagrange::attribute_matrix_view<Scalar>(mesh, result.harmonic_id);

    // Print norms.
    lagrange::logger().info("||V_input|| = {:.6f}", input.norm());
    lagrange::logger().info("||V_exact|| = {:.6f}", exact.norm());
    lagrange::logger().info("||V_coexact|| = {:.6f}", coexact.norm());
    lagrange::logger().info("||V_harmonic|| = {:.6f}", harmonic.norm());
    lagrange::logger().info("||residual|| = {:.2e}", (input - exact - coexact - harmonic).norm());

    // Extract per-vertex tangent bases as (nv, 3) matrices.
    const Index nv = mesh.get_num_vertices();
    MatrixX3 basis_x(nv, 3);
    MatrixX3 basis_y(nv, 3);
    for (Index v = 0; v < nv; ++v) {
        const auto basis = ops.vertex_basis(v); // 3x2
        basis_x.row(v) = basis.col(0).transpose();
        basis_y.row(v) = basis.col(1).transpose();
    }

    // Compute bounding box for side-by-side layout.
    const auto positions = lagrange::vertex_view(mesh);
    const Scalar spacing = 1.3 * (positions.col(0).maxCoeff() - positions.col(0).minCoeff());

    // Visualize with Polyscope.
    polyscope::init(args.headless ? "openGL_mock" : "auto");
    polyscope::view::setUpDir(polyscope::UpDir::ZUp);

    // Register a Polyscope mesh translated by offset, with a tangent vector field.
    auto register_field = [&](std::string_view name, lagrange::AttributeId id, Scalar offset) {
        // Project 3D vectors to 2D tangent coordinates for Polyscope: (nv, 3) -> (nv, 2).
        const auto field = lagrange::attribute_matrix_view<Scalar>(mesh, id);
        MatrixX2 tangent_field(nv, 2);
        for (Index v = 0; v < nv; ++v) {
            tangent_field(v, 0) = field.row(v).dot(basis_x.row(v));
            tangent_field(v, 1) = field.row(v).dot(basis_y.row(v));
        }

        auto* ps_mesh = lagrange::polyscope::register_mesh(name, mesh);
        ps_mesh->setShadeStyle(polyscope::MeshShadeStyle::Smooth);
        ps_mesh->setPosition({static_cast<float>(offset), 0.f, 0.f});
        ps_mesh
            ->addVertexTangentVectorQuantity("field", tangent_field, basis_x, basis_y, args.nrosy)
            ->setEnabled(true);
    };

    register_field("Input", field_id, 0);
    register_field("Exact (curl-free)", result.exact_id, spacing);
    register_field("Co-exact (div-free)", result.coexact_id, 2 * spacing);
    register_field("Harmonic", result.harmonic_id, 3 * spacing);

    if (!args.headless) {
        polyscope::show();
    }
    polyscope::shutdown();
    return 0;
}
