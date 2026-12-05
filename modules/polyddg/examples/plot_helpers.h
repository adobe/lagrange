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
#pragma once

// clang-format off
#include <lagrange/utils/warnoff.h>
#include <imgui.h>
#include <implot.h>
#include <polyscope/polyscope.h>
#include <polyscope/surface_mesh.h>
#include <lagrange/utils/warnon.h>
// clang-format on

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

inline size_t update_hovered_and_selected_mode(
    const std::vector<polyscope::SurfaceVertexScalarQuantity*>& modes,
    const std::vector<double>& frequencies,
    const std::vector<ImPlotPoint>& segments,
    size_t& selected_mode)
{
    const float ui_scale = polyscope::options::uiScale;
    const size_t num_modes = modes.size();
    const auto limits = ImPlot::GetPlotLimits();
    size_t hovered_mode = num_modes;
    if (ImPlot::IsPlotHovered()) {
        const ImVec2 mouse = ImGui::GetMousePos();
        double nearest_distance = 7.f * ui_scale;
        for (size_t i = 0; i < num_modes; ++i) {
            if (!limits.Y.Contains(frequencies[i]) || segments[2 * i + 1].x < limits.X.Min ||
                segments[2 * i].x > limits.X.Max) {
                continue;
            }
            const ImVec2 a = ImPlot::PlotToPixels(segments[2 * i]);
            const ImVec2 b = ImPlot::PlotToPixels(segments[2 * i + 1]);
            const auto [left, right] = std::minmax(a.x, b.x);
            const float dx = mouse.x - std::clamp(mouse.x, left, right);
            const double distance = std::hypot(dx, a.y - mouse.y);
            if (distance < nearest_distance) {
                hovered_mode = i;
                nearest_distance = distance;
            }
        }
        if (hovered_mode < num_modes) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            ImGui::SetTooltip(
                "Mode %zu | omega = %.8g",
                hovered_mode + 1,
                frequencies[hovered_mode]);
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                modes[hovered_mode]->setEnabled(true);
                selected_mode = hovered_mode;
            }
        }
    }
    return hovered_mode;
}

inline void display_energy_plot(
    const std::vector<polyscope::SurfaceVertexScalarQuantity*>& modes,
    const std::vector<double>& frequencies,
    std::vector<ImPlotPoint>& segments,
    size_t& selected_mode,
    float frequency_delta)
{
    const float ui_scale = polyscope::options::uiScale;
    const size_t num_modes = modes.size();
    if (ImPlot::BeginPlot(
            "##energy",
            ImVec2(-1, -1),
            ImPlotFlags_NoLegend | ImPlotFlags_NoMouseText | ImPlotFlags_NoMenus)) {
        ImPlot::SetupAxes(
            nullptr,
            "omega [1/m]",
            ImPlotAxisFlags_NoDecorations | ImPlotAxisFlags_Lock);
        const double min_omega = 0.8 * frequencies.front();
        ImPlot::SetupAxesLimits(0.0, 1.0, min_omega, 1.25 * frequencies.back());
        ImPlot::SetupAxisScale(ImAxis_Y1, ImPlotScale_Log10);
        ImPlot::SetupAxisLimitsConstraints(
            ImAxis_Y1,
            min_omega,
            std::numeric_limits<double>::infinity());

        // Near-degenerate levels split the original horizontal span.
        for (size_t group_begin = 0, group_end = 0; group_begin < num_modes;
             group_begin = group_end) {
            for (group_end = group_begin + 1;
                 group_end < num_modes &&
                 frequencies[group_end] - frequencies[group_begin] <= frequency_delta;
                 ++group_end) {
            }
            const double group_size = double(group_end - group_begin);
            const double gap = 0.16 / group_size;
            const double width = (0.8 - (group_size - 1) * gap) / group_size;
            for (size_t i = group_begin; i < group_end; ++i) {
                const double x = 0.1 + double(i - group_begin) * (width + gap);
                segments[2 * i] = {x, frequencies[i]};
                segments[2 * i + 1] = {x + width, frequencies[i]};
            }
        }

        const size_t hovered_mode =
            update_hovered_and_selected_mode(modes, frequencies, segments, selected_mode);
        for (size_t i = 0; i < num_modes; ++i) {
            const bool selected = i == selected_mode;
            const char* label = modes[i]->name.c_str();
            ImPlotSpec spec;
            spec.LineColor = ImPlot::GetColormapColor(selected ? 1 : 0);
            spec.LineWeight = (selected || i == hovered_mode ? 3.f : 1.5f) * ui_scale;
            const double xs[] = {segments[2 * i].x, segments[2 * i + 1].x};
            const double ys[] = {frequencies[i], frequencies[i]};
            ImPlot::PlotLine(label, xs, ys, 2, spec);
        }
        ImPlot::EndPlot();
    }
}

inline void display_scatter_plot(
    const std::vector<polyscope::SurfaceVertexScalarQuantity*>& modes,
    const std::vector<double>& frequencies,
    std::vector<ImPlotPoint>& segments,
    size_t& selected_mode)
{
    const float ui_scale = polyscope::options::uiScale;
    const size_t num_modes = modes.size();
    if (ImPlot::BeginPlot(
            "##scatter",
            ImVec2(-1, -1),
            ImPlotFlags_NoLegend | ImPlotFlags_NoMouseText | ImPlotFlags_NoMenus)) {
        ImPlot::SetupAxes("Mode", "omega [1/m]");
        ImPlot::SetupAxesLimits(0.5, double(num_modes) + 0.5, 0.0, 1.25 * frequencies.back());
        ImPlot::SetupAxisScale(ImAxis_Y1, ImPlotScale_Linear);
        ImPlot::SetupAxisLimitsConstraints(ImAxis_Y1, 0.0, std::numeric_limits<double>::infinity());

        for (size_t i = 0; i < num_modes; ++i) {
            segments[2 * i] = {double(i + 1), frequencies[i]};
            segments[2 * i + 1] = segments[2 * i];
        }

        const size_t hovered_mode =
            update_hovered_and_selected_mode(modes, frequencies, segments, selected_mode);
        for (size_t i = 0; i < num_modes; ++i) {
            const bool selected = i == selected_mode;
            const char* label = modes[i]->name.c_str();
            ImPlotSpec spec;
            spec.LineColor = ImPlot::GetColormapColor(selected ? 1 : 0);
            spec.LineWeight = (selected || i == hovered_mode ? 3.f : 1.5f) * ui_scale;
            spec.Marker = selected ? ImPlotMarker_Diamond : ImPlotMarker_Circle;
            spec.MarkerSize = (selected ? 6.f : 4.f) * ui_scale;
            ImPlot::PlotScatter(label, &frequencies[i], 1, 1, double(i + 1), spec);
        }
        ImPlot::EndPlot();
    }
}
