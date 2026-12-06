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
#include "plot_helpers.h"

#include <lagrange/Logger.h>
#include <lagrange/SurfaceMesh.h>
#include <lagrange/io/load_mesh.h>
#include <lagrange/mesh_cleanup/remove_isolated_vertices.h>
#include <lagrange/polyddg/DifferentialOperators.h>
#include <lagrange/polyscope/register_mesh.h>
#include <lagrange/solver/eigen_solvers.h>
#include <lagrange/utils/assert.h>
#include <lagrange/utils/fmt/format.h>

// clang-format off
#include <lagrange/utils/warnoff.h>
#include <imgui.h>
#include <implot.h>
#include <polyscope/polyscope.h>
#include <polyscope/surface_mesh.h>
#include <polyscope/view.h>
#include <lagrange/utils/warnon.h>
// clang-format on

#include <CLI/CLI.hpp>
#include <Eigen/Core>
#include <Eigen/Sparse>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

/**
 * Visualize the lowest-frequency vibration modes (Chladni patterns) of a surface mesh.
 *
 * Solves the generalized eigenvalue problem L x = lambda M x, where L = d0^T M1 d0 is the polyddg
 * Laplacian and M = star0 is the vertex mass matrix. The square-root eigenvalues are angular
 * wavenumbers in inverse mesh units, or angular frequencies assuming unit wave speed.
 *
 */
int main(int argc, char** argv)
{
    using Scalar = double;
    using Index = uint32_t;
    using SurfaceMesh = lagrange::SurfaceMesh<Scalar, Index>;
    using VectorX = Eigen::Matrix<Scalar, Eigen::Dynamic, 1>;

    struct
    {
        std::string input;
        size_t num_modes = 17;
        float regularization_weight = 1e-8f;
        float frequency_delta = 1e-1f;
        bool headless = false;
    } args;

    CLI::App app{
        "Visualize the lowest-frequency Laplacian eigenmodes (Chladni patterns) of a mesh."};
    app.add_option("input", args.input, "Input surface mesh.")
        ->required()
        ->check(CLI::ExistingFile);
    app.add_option("--num-modes,-n", args.num_modes, "Number of eigenmodes to compute.")
        ->check(CLI::PositiveNumber)
        ->capture_default_str();
    app.add_option(
           "--regularization-weight",
           args.regularization_weight,
           "Multiple of the mass matrix added to the singular Laplacian for shift-invert.")
        ->check(CLI::PositiveNumber)
        ->capture_default_str();
    app.add_option(
           "--frequency-delta",
           args.frequency_delta,
           "Frequency difference below which levels are grouped side by side.")
        ->check(CLI::NonNegativeNumber)
        ->capture_default_str();
    app.add_flag(
        "--headless",
        args.headless,
        "Render both spectrum views with Polyscope's mock backend without opening a window.");
    CLI11_PARSE(app, argc, argv)

    // Line elements would become zero-area 2-vertex facets, breaking the polyddg operators.
    // Isolated vertices have zero mass, which the eigensolver cannot handle.
    lagrange::io::LoadOptions load_options;
    load_options.load_lines = false;
    load_options.stitch_vertices = true;
    auto mesh = lagrange::io::load_mesh<SurfaceMesh>(args.input, load_options);
    lagrange::remove_isolated_vertices(mesh);
    const Index num_vertices = mesh.get_num_vertices();
    la_runtime_assert(
        args.num_modes < num_vertices,
        "Number of modes must be smaller than the number of vertices.");
    lagrange::logger().info(
        "Loaded mesh: {} vertices, {} facets",
        num_vertices,
        mesh.get_num_facets());

    // Build operators and check solvability.
    lagrange::polyddg::DifferentialOperators<Scalar, Index> operators(mesh);
    const Eigen::SparseMatrix<Scalar> laplacian = operators.laplacian();
    const Eigen::SparseMatrix<Scalar> mass = operators.star0();
    la_runtime_assert(
        Eigen::Map<const VectorX>(laplacian.valuePtr(), laplacian.nonZeros()).allFinite(),
        "Laplacian has non-finite entries: the mesh likely contains zero-area facets.");
    la_runtime_assert(
        (mass.diagonal().array() > 0).all(),
        "Mass matrix has non-positive entries: the mesh likely contains zero-area facets.");

    // Eigen problem with regularization.
    const auto regularization_weight = static_cast<Scalar>(args.regularization_weight);
    const Eigen::SparseMatrix<Scalar> regularized_laplacian =
        laplacian + regularization_weight * mass;
    const auto eigen_result = lagrange::solver::generalized_selfadjoint_eigen_smallest<Scalar>(
        regularized_laplacian,
        mass,
        args.num_modes);
    la_runtime_assert(eigen_result.is_successful(), "Eigen solver failed to converge.");

    // Drop zero-frequency eigenvectors, one per connected components.
    std::vector<Eigen::Index> sorted_mode_indices;
    for (Eigen::Index mode_index = 0; mode_index < eigen_result.eigenvalues.size(); ++mode_index) {
        if (eigen_result.eigenvalues[mode_index] > 2 * regularization_weight) {
            sorted_mode_indices.push_back(mode_index);
        }
    }
    const size_t num_dropped_modes =
        static_cast<size_t>(eigen_result.eigenvalues.size()) - sorted_mode_indices.size();
    lagrange::logger().info("Dropped {} zero-frequency eigenvectors", num_dropped_modes);
    la_runtime_assert(!sorted_mode_indices.empty(), "No non-zero frequency mode found.");

    // Sort modes by eigenvalue.
    std::sort(
        sorted_mode_indices.begin(),
        sorted_mode_indices.end(),
        [&](Eigen::Index lhs_index, Eigen::Index rhs_index) {
            return eigen_result.eigenvalues[lhs_index] < eigen_result.eigenvalues[rhs_index];
        });

    // Init polyscope.
    polyscope::init(args.headless ? "openGL_mock" : "auto");
    polyscope::view::setUpDir(polyscope::UpDir::ZUp);

    // Register mesh.
    auto* polyscope_mesh = lagrange::polyscope::register_mesh("mesh", mesh);
    polyscope_mesh->setShadeStyle(polyscope::MeshShadeStyle::Smooth);

    // Register modes.
    std::vector<polyscope::SurfaceVertexScalarQuantity*> modes;
    std::vector<double> frequencies;
    for (size_t mode_rank = 0; mode_rank < sorted_mode_indices.size(); ++mode_rank) {
        const Eigen::Index mode_index = sorted_mode_indices[mode_rank];
        const Scalar eigenvalue = eigen_result.eigenvalues[mode_index] - regularization_weight;
        const Scalar omega = std::sqrt(eigenvalue);
        const VectorX eigenvector = eigen_result.eigenvectors.col(mode_index);
        const auto label = lagrange::format("mode {:03} omega {:.4f}", mode_rank + 1, omega);
        lagrange::logger().info(label);
        auto* quantity = polyscope_mesh->addVertexScalarQuantity(
            label,
            eigenvector,
            polyscope::DataType::SYMMETRIC);
        modes.push_back(quantity);
        frequencies.push_back(omega);
    }
    la_debug_assert(modes.size() == sorted_mode_indices.size());
    la_runtime_assert(!modes.empty());
    modes.front()->setEnabled(true);

    // Custom UI panel.
    const size_t num_modes = modes.size();
    const float ui_scale = polyscope::options::uiScale;
    const float margin = 10.f * ui_scale;
    std::vector<ImPlotPoint> segments(2 * num_modes);
    int32_t plot_type = 0;
    polyscope::options::openImGuiWindowForUserCallback = false;
    polyscope::state::userCallback = [&]() {
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(
            ImVec2(
                viewport->WorkPos.x + viewport->WorkSize.x - margin,
                viewport->WorkPos.y + margin),
            ImGuiCond_Always,
            ImVec2(1.f, 0.f));
        ImGui::SetNextWindowSize(
            ImVec2(400.f * ui_scale, 500.f * ui_scale),
            ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Spectrum")) {
            ImGui::Text("%zu modes (%zu kernel modes omitted)", num_modes, num_dropped_modes);

            ImGui::Combo("Plot", &plot_type, "Levels\0Scatter\0");

            size_t selected_mode = num_modes;
            for (size_t i = 0; i < num_modes; ++i) {
                if (modes[i]->isEnabled()) selected_mode = i;
            }
            if (selected_mode < num_modes) {
                ImGui::Text(
                    "Mode %zu | omega = %.6g",
                    selected_mode + 1,
                    frequencies[selected_mode]);
            } else {
                ImGui::Text("Click a level or point to display its eigenmode.");
            }

            switch (plot_type) {
            case 0:
                ImGui::SliderFloat(
                    "Group tolerance",
                    &args.frequency_delta,
                    0.01f,
                    1.f,
                    "%.6g",
                    ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
                display_energy_plot(
                    modes,
                    frequencies,
                    segments,
                    selected_mode,
                    args.frequency_delta);
                break;
            case 1: display_scatter_plot(modes, frequencies, segments, selected_mode); break;
            default: la_runtime_assert(false, "Invalid spectrum plot type."); break;
            }
        }
        ImGui::End();
    };

    if (args.headless) {
        for (plot_type = 0; plot_type < 2; ++plot_type) {
            polyscope::frameTick();
            polyscope::frameTick();
        }
    } else {
        polyscope::show();
    }
    polyscope::shutdown();
    return 0;
}
