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
#include <lagrange/geodesic/GeodesicEngineDGPC.h>

#include <lagrange/Attribute.h>
#include <lagrange/Logger.h>
#include <lagrange/SurfaceMesh.h>
#include <lagrange/SurfaceMeshTypes.h>
#include <lagrange/common.h>
#include <lagrange/compute_facet_normal.h>
#include <lagrange/compute_vertex_valence.h>
#include <lagrange/geodesic/api.h>
#include <lagrange/internal/constants.h>
#include <lagrange/internal/find_attribute_utils.h>
#include <lagrange/utils/assert.h>
#include <lagrange/utils/safe_cast.h>
#include <lagrange/views.h>

#include <Eigen/Core>
#include <Eigen/Geometry>

#include <algorithm>
#include <array>
#include <cmath>
#include <exception>
#include <functional>
#include <limits>
#include <list>
#include <map>
#include <queue>
#include <vector>

namespace lagrange::geodesic {
namespace {

// Kahan's rearrangement of Heron's formula returns four times the triangle area.
double heron_area_stable(double a, double b, double c)
{
    std::array<double, 3> lengths = {a, b, c};
    std::sort(lengths.begin(), lengths.end(), std::greater<double>());
    a = lengths[0];
    b = lengths[1];
    c = lengths[2];
    const double r = (a + (b + c)) * (c - (a - b)) * (c + (a - b)) * (a + (b - c));
    return std::sqrt(std::max(0.0, r));
}

Eigen::Vector3d intrinsic_opposite_vertex(double base, double side_j, double side_k)
{
    const double x = 0.5 * (base + (side_j - side_k) * (side_j + side_k) / base);
    const double y = heron_area_stable(base, side_j, side_k) / (2 * base);
    return {x, y, 0};
}

} // namespace

template <typename Scalar, typename Index>
GeodesicEngineDGPC<Scalar, Index>::GeodesicEngineDGPC(Mesh& mesh, const Options& options)
    : Super(mesh)
{
    if (mesh.get_dimension() != 3) {
        throw std::runtime_error("Input mesh must be 3D mesh.");
    }
    if (!mesh.is_triangle_mesh()) {
        throw std::runtime_error("Input mesh must be triangle mesh.");
    }
    mesh.initialize_edges();
    m_facet_normal_attr_id = compute_facet_normal(mesh);
    if (!options.mollification.has_value()) return;

    const double margin = options.mollification.value();
    la_runtime_assert(
        std::isfinite(margin) && margin >= 0,
        "The mollification margin must be finite and nonnegative.");
    const auto vertices = vertex_view(mesh);
    auto edge_length = [&](Index a, Index b) {
        return (vertices.row(a).template cast<double>() - vertices.row(b).template cast<double>())
            .norm();
    };
    double delta = margin;
    if (options.relative && margin > 0 && mesh.get_num_edges() > 0) {
        double sum = 0;
        for (Index e = 0; e < mesh.get_num_edges(); ++e) {
            const auto v = mesh.get_edge_vertices(e);
            sum += edge_length(v[0], v[1]);
        }
        la_runtime_assert(
            sum > 0,
            "Relative mollification requires a positive mean edge length. Use an absolute margin.");
        delta *= sum / mesh.get_num_edges();
    }
    for (Index f = 0; f < mesh.get_num_facets(); ++f) {
        const auto v = mesh.get_facet_vertices(f);
        const std::array<double, 3> lengths = {
            edge_length(v[0], v[1]),
            edge_length(v[1], v[2]),
            edge_length(v[2], v[0])};
        for (size_t i = 0; i < 3; ++i) {
            m_mollification_epsilon = std::max(
                m_mollification_epsilon,
                lengths[i] - lengths[(i + 1) % 3] - lengths[(i + 2) % 3] + delta);
        }
    }
}

template <typename Scalar, typename Index>
SingleSourceGeodesicResult GeodesicEngineDGPC<Scalar, Index>::single_source_geodesic(
    const SingleSourceGeodesicOptions& options)
{
    auto normals = attribute_matrix_view<Scalar>(this->mesh(), m_facet_normal_attr_id);
    Scalar radius = static_cast<Scalar>(options.radius);
    if (radius <= 0.0) {
        radius = std::numeric_limits<Scalar>::max();
    }

    using HighResScalar = double;
    using HighResArray = Eigen::Matrix<HighResScalar, Eigen::Dynamic, 1, Eigen::ColMajor>;
    using HighResVector = Eigen::Matrix<HighResScalar, 3, 1>;
    const HighResScalar EPS = 1e-12;
    const Scalar INVALID = -1;
    Eigen::Matrix<HighResScalar, 3, 1> bc(
        1.0 - options.source_facet_bc[0] - options.source_facet_bc[1],
        options.source_facet_bc[0],
        options.source_facet_bc[1]); // A non-const copy.

    const auto vertices = vertex_view(this->mesh());
    const auto facets = facet_view(this->mesh());
    const Index num_vertices = this->mesh().get_num_vertices();
    HighResArray geodesic_distance(num_vertices, 1);
    HighResArray theta(num_vertices, 1);
    geodesic_distance.setConstant(INVALID);
    theta.setZero();
    HighResVector ref_dir_hr(options.ref_dir[0], options.ref_dir[1], options.ref_dir[2]);

    using Entry = std::pair<Index, HighResScalar>;
    auto comp = [](const Entry& e1, const Entry& e2) { return e1.second > e2.second; };
    std::priority_queue<Entry, std::vector<Entry>, decltype(comp)> Q(comp);

    const auto seed_facet = facets.row(options.source_facet_id);
    std::array<HighResVector, 3> seed_positions;
    for (Index i = 0; i < 3; ++i) {
        seed_positions[i] = vertices.row(seed_facet[i]).template cast<HighResScalar>();
    }
    const HighResVector seed_normal =
        normals.row(options.source_facet_id).template cast<HighResScalar>();
    ref_dir_hr -= ref_dir_hr.dot(seed_normal) * seed_normal;
    if (ref_dir_hr.norm() < EPS) {
        logger().warn("ref_dir is parallel to the seed facet normal. Using second_ref_dir.");
        ref_dir_hr << options.second_ref_dir[0], options.second_ref_dir[1],
            options.second_ref_dir[2];
        ref_dir_hr -= ref_dir_hr.dot(seed_normal) * seed_normal;
        la_runtime_assert(
            ref_dir_hr.norm() > EPS,
            "Both ref_dir and second_ref_dir are parallel to the seed facet normal.");
    }
    ref_dir_hr.stableNormalize();

    HighResVector angle_normal = seed_normal;
    if (m_mollification_epsilon > 0) {
        const HighResVector axis = (seed_positions[1] - seed_positions[0]).normalized();
        const HighResVector transverse = seed_normal.cross(axis);
        ref_dir_hr = HighResVector(ref_dir_hr.dot(axis), ref_dir_hr.dot(transverse), 0);
        if (ref_dir_hr.squaredNorm() == 0) ref_dir_hr = HighResVector::UnitX();
        const double l01 = (seed_positions[1] - seed_positions[0]).norm() + m_mollification_epsilon;
        const double l02 = (seed_positions[2] - seed_positions[0]).norm() + m_mollification_epsilon;
        const double l12 = (seed_positions[2] - seed_positions[1]).norm() + m_mollification_epsilon;
        seed_positions[0].setZero();
        seed_positions[1] = HighResVector(l01, 0, 0);
        seed_positions[2] = intrinsic_opposite_vertex(l01, l02, l12);
        angle_normal = HighResVector::UnitZ();
    }
    auto seed_polar_angle = [&](const HighResVector& ray) {
        return atan2(ref_dir_hr.cross(ray).dot(angle_normal), ref_dir_hr.dot(ray));
    };

    auto initialize_from_facet = [&]() {
        const HighResVector p =
            seed_positions[0] * bc[0] + seed_positions[1] * bc[1] + seed_positions[2] * bc[2];
        for (Index i = 0; i < 3; ++i) {
            const HighResVector ray = seed_positions[i] - p;
            const Index v = seed_facet[i];
            geodesic_distance(v, 0) = ray.norm();
            theta(v, 0) = seed_polar_angle(ray);
            Q.push({v, geodesic_distance(v, 0)});
        }
    };
    auto initialize_from_vertex = [&](Index seed_corner) {
        const Index seed_vertex_id = seed_facet[seed_corner];
        std::vector<Index> one_ring;
        this->mesh().foreach_facet_around_vertex(seed_vertex_id, [&](Index fi) {
            one_ring.push_back(fi);
        });
        std::map<Index, Index> next_vertex;
        std::map<Index, Index> prev_vertex;
        for (const auto fi : one_ring) {
            Index f_vi = 0;
            for (f_vi = 0; f_vi < 3; f_vi++) {
                if (facets(fi, f_vi) == seed_vertex_id) {
                    break;
                }
            }
            la_runtime_assert(f_vi < 3);
            Index next_v = facets(fi, (f_vi + 1) % 3);
            Index prev_v = facets(fi, (f_vi + 2) % 3);
            la_runtime_assert(next_vertex.find(next_v) == next_vertex.end());
            next_vertex[next_v] = prev_v;
            prev_vertex[prev_v] = next_v;
        }
        // Chain one ring vertices together.
        // TODO: handle non-manifold vertices.
        std::list<Index> one_ring_chain;
        const Index start_corner = seed_corner == 0 ? 1 : 0;
        const Index start_vertex_id = seed_facet[start_corner];
        la_runtime_assert(start_vertex_id != seed_vertex_id);

        one_ring_chain.push_back(start_vertex_id);
        auto itr = next_vertex.find(start_vertex_id);
        while (itr != next_vertex.end() && itr->second != one_ring_chain.front()) {
            one_ring_chain.push_back(itr->second);
            itr = next_vertex.find(one_ring_chain.back());
        }
        itr = prev_vertex.find(start_vertex_id);
        while (itr != prev_vertex.end() && itr->second != one_ring_chain.back()) {
            one_ring_chain.push_front(itr->second);
            itr = prev_vertex.find(one_ring_chain.front());
        }
        la_runtime_assert(one_ring_chain.size() >= 2);
        const auto next = next_vertex.find(one_ring_chain.back());
        const bool on_boundary =
            next == next_vertex.end() || next->second != one_ring_chain.front();
        const Index one_ring_size = safe_cast<Index>(one_ring_chain.size());
        Index start_vertex_local_id = 0;
        std::vector<HighResVector> one_ring_vertices;
        std::vector<Index> one_ring_indices;
        one_ring_vertices.reserve(one_ring_size);
        one_ring_indices.reserve(one_ring_size);
        for (const auto v : one_ring_chain) {
            one_ring_vertices.push_back(vertices.row(v).template cast<HighResScalar>());
            one_ring_indices.push_back(v);
            if (v == start_vertex_id) {
                start_vertex_local_id = safe_cast<Index>(one_ring_vertices.size()) - 1;
            }
        }

        const HighResVector p = vertices.row(seed_vertex_id).template cast<HighResScalar>();
        std::vector<HighResScalar> angles(one_ring_size, 0);
        HighResScalar total_angle = 0.0;
        for (Index i = 0; i < one_ring_size; i++) {
            const HighResVector e_curr = one_ring_vertices[i] - p;
            const HighResVector e_next = one_ring_vertices[(i + 1) % one_ring_size] - p;
            if (i != one_ring_size - 1 || !on_boundary) {
                if (m_mollification_epsilon > 0) {
                    const double a = e_curr.norm() + m_mollification_epsilon;
                    const double b = e_next.norm() + m_mollification_epsilon;
                    const double c = (e_next - e_curr).norm() + m_mollification_epsilon;
                    angles[i] = atan2(heron_area_stable(a, b, c), a * a + b * b - c * c);
                } else {
                    angles[i] = atan2(e_curr.cross(e_next).norm(), e_curr.dot(e_next));
                }
                la_runtime_assert(angles[i] >= 0.0);
                total_angle += angles[i];
            }
        }
        la_runtime_assert(total_angle > 0.0);
        if (!on_boundary) {
            for (Index i = 0; i < one_ring_size; i++) {
                angles[i] = angles[i] / total_angle * 2 * lagrange::internal::pi;
            }
        }

        const HighResScalar start_vertex_theta =
            seed_polar_angle(seed_positions[start_corner] - seed_positions[seed_corner]);
        la_runtime_assert(std::isfinite(start_vertex_theta));
        HighResScalar angle_cumu = start_vertex_theta;
        for (Index i = 0; i < start_vertex_local_id; i++) {
            angle_cumu -= angles[i];
        }
        for (Index i = 0; i < one_ring_size; i++) {
            angle_cumu = std::remainder(angle_cumu, 2 * lagrange::internal::pi);

            geodesic_distance(one_ring_indices[i], 0) =
                (one_ring_vertices[i] - p).norm() + m_mollification_epsilon;
            la_runtime_assert(std::isfinite(angle_cumu));
            theta(one_ring_indices[i], 0) = angle_cumu;
            angle_cumu += angles[i];
            if (i != one_ring_size - 1 || !on_boundary) {
                Q.push({one_ring_indices[i], geodesic_distance(one_ring_indices[i], 0)});
            }
        }
        geodesic_distance(seed_vertex_id, 0) = 0.0;
        theta(seed_vertex_id, 0) = 0.0;
    };

    auto try_compute_dgpc = [this, &vertices, &geodesic_distance, radius, EPS, INVALID, &theta](
                                Index vi,
                                Index vj,
                                Index vk) -> bool {
        const HighResScalar Uj = geodesic_distance(vj, 0);
        const HighResScalar Uk = geodesic_distance(vk, 0);
        if (Uj == INVALID || Uk == INVALID) {
            return false;
        }

        HighResVector pi = vertices.row(vi).template cast<HighResScalar>();
        HighResVector pj = vertices.row(vj).template cast<HighResScalar>();
        HighResVector pk = vertices.row(vk).template cast<HighResScalar>();
        if (m_mollification_epsilon > 0) {
            const double base = (pk - pj).norm() + m_mollification_epsilon;
            const double side_j = (pi - pj).norm() + m_mollification_epsilon;
            const double side_k = (pi - pk).norm() + m_mollification_epsilon;
            pi = intrinsic_opposite_vertex(base, side_j, side_k);
            pj.setZero();
            pk = HighResVector(base, 0, 0);
        }

        const HighResVector ekj = pk - pj;
        const HighResScalar lkj = ekj.norm();
        const HighResScalar H = heron_area_stable(Uj, Uk, lkj);
        la_runtime_assert(std::isfinite(H));

        const HighResVector ej = pj - pi;
        const HighResVector ek = pk - pi;
        const HighResScalar A = ej.cross(ek).norm();
        const HighResScalar xj = A * (lkj * lkj + (Uk - Uj) * (Uk + Uj)) + ek.dot(ekj) * H;
        const HighResScalar xk = A * (lkj * lkj + (Uj - Uk) * (Uj + Uk)) - ej.dot(ekj) * H;
        const HighResScalar dijk_through_j = Uj + ej.norm();
        const HighResScalar dijk_through_k = Uk + ek.norm();
        HighResScalar alpha = -1;
        HighResScalar Uijk = 0.0;
        if (xj > 0.0 && xk > 0.0) {
            Uijk = (xj * ej + xk * ek).norm() / (2 * A * lkj * lkj);
        } else {
            if (dijk_through_j < dijk_through_k) {
                alpha = 0.0;
                Uijk = dijk_through_j;
            } else {
                alpha = 1.0;
                Uijk = dijk_through_k;
            }
        }
        HighResScalar height = H * 0.25 / lkj;
        la_runtime_assert(Uijk > height);
        if (Uijk > radius && (height > radius || alpha >= 0)) {
            return false;
        }

        const HighResScalar curr_dist = geodesic_distance(vi, 0);
        if (curr_dist < 0.0 || (curr_dist / Uijk > 1.0 + EPS && curr_dist > Uijk + EPS)) {
            geodesic_distance(vi, 0) = Uijk;
            if (alpha == -1) {
                HighResScalar phi_ij_cos =
                    (Uj * Uj + Uijk * Uijk - ej.squaredNorm()) / (2 * Uj * Uijk);
                if (phi_ij_cos < -1.0)
                    phi_ij_cos = -1.0;
                else if (phi_ij_cos > 1.0)
                    phi_ij_cos = 1.0;
                const HighResScalar phi_ij = acos(phi_ij_cos);
                la_runtime_assert(std::isfinite(phi_ij));

                HighResScalar phi_ki_cos =
                    (Uk * Uk + Uijk * Uijk - ek.squaredNorm()) / (2 * Uk * Uijk);
                if (phi_ki_cos < -1.0)
                    phi_ki_cos = -1.0;
                else if (phi_ki_cos > 1.0)
                    phi_ki_cos = 1.0;
                const HighResScalar phi_ki = acos(phi_ki_cos);
                la_runtime_assert(std::isfinite(phi_ki));

                if (phi_ij < 1e-12 && phi_ki < 1e-12) {
                    alpha = 0.5;
                } else {
                    alpha = phi_ij / (phi_ij + phi_ki);
                }
                la_runtime_assert(std::isfinite(alpha));
            }

            const HighResScalar& tj = theta(vj, 0);
            const HighResScalar& tk = theta(vk, 0);
            if (std::abs(tk - tj) > lagrange::internal::pi) {
                theta(vi, 0) = (1.0 - alpha) * tj + alpha * tk +
                               ((tj < tk) ? (1.0 - alpha) : alpha) * 2 * lagrange::internal::pi;
                if (theta(vi, 0) > lagrange::internal::pi) {
                    theta(vi, 0) -= 2 * lagrange::internal::pi;
                }
            } else {
                theta(vi, 0) = (1.0 - alpha) * tj + alpha * tk;
            }
            return true;
        }
        return false;
    };

    int min_index, max_index;
    if (bc.maxCoeff(&max_index) > 1.0 - EPS) {
        initialize_from_vertex(safe_cast<Index>(max_index));
    } else if (bc.minCoeff(&min_index) < EPS) {
        // Seed point is either very close to an edge or outside of the
        // triangle.  Modify the point so it is inside of the face.
        bc[min_index] = EPS;
        bc[(min_index + 1) % 3] = 1.0f - bc[(min_index + 2) % 3] - bc[min_index];
        la_runtime_assert(bc.minCoeff() >= 0.0);
        initialize_from_facet();
    } else {
        initialize_from_facet();
    }

    Index counter = 0;
    std::vector<Index> counters(num_vertices, 0);
    auto valence_attr_id = compute_vertex_valence(this->mesh());
    const auto& valence = attribute_matrix_view<Index>(this->mesh(), valence_attr_id);
    la_runtime_assert(!Q.empty());
    std::vector<Index> adj_facets;
    while (!Q.empty()) {
        const auto entry = Q.top();
        const auto v = entry.first;
        la_runtime_assert(entry.second != -1);
        la_runtime_assert(geodesic_distance(v, 0) != -1);
        Q.pop();
        counter++;
        if (entry.second > geodesic_distance(v, 0)) {
            continue;
        }
        counters[v]++;
        if (counters[v] > valence(v, 0)) continue;

        adj_facets.clear();
        this->mesh().foreach_facet_around_vertex(v, [&](Index fi) { adj_facets.push_back(fi); });
        for (const auto fi : adj_facets) {
            const Eigen::Matrix<Index, 3, 1> f = facets.row(fi);
            if (f[0] == v) {
                if (try_compute_dgpc(f[1], v, f[2])) {
                    Q.push({f[1], geodesic_distance(f[1], 0)});
                }
                if (try_compute_dgpc(f[2], v, f[1])) {
                    Q.push({f[2], geodesic_distance(f[2], 0)});
                }
            } else if (f[1] == v) {
                if (try_compute_dgpc(f[0], v, f[2])) {
                    Q.push({f[0], geodesic_distance(f[0], 0)});
                }
                if (try_compute_dgpc(f[2], v, f[0])) {
                    Q.push({f[2], geodesic_distance(f[2], 0)});
                }
            } else {
                la_runtime_assert(f[2] == v);
                if (try_compute_dgpc(f[0], v, f[1])) {
                    Q.push({f[0], geodesic_distance(f[0], 0)});
                }
                if (try_compute_dgpc(f[1], v, f[0])) {
                    Q.push({f[1], geodesic_distance(f[1], 0)});
                }
            }
        }
    }

    auto geodesic_attr_id = internal::find_or_create_attribute<Scalar>(
        this->mesh(),
        options.output_geodesic_attribute_name,
        AttributeElement::Vertex,
        AttributeUsage::Scalar,
        1,
        internal::ResetToDefault::No);
    attribute_vector_ref<Scalar>(this->mesh(), options.output_geodesic_attribute_name) =
        geodesic_distance.template cast<Scalar>();
    auto polar_angle_attr_id = internal::find_or_create_attribute<Scalar>(
        this->mesh(),
        options.output_polar_angle_attribute_name,
        AttributeElement::Vertex,
        AttributeUsage::Scalar,
        1,
        internal::ResetToDefault::No);
    attribute_vector_ref<Scalar>(this->mesh(), options.output_polar_angle_attribute_name) =
        theta.template cast<Scalar>();

    return {geodesic_attr_id, polar_angle_attr_id};
}

#define LA_X_GeodesicEngineDGPC(_, Scalar, Index) \
    template class LA_GEODESIC_API GeodesicEngineDGPC<Scalar, Index>;
LA_SURFACE_MESH_X(GeodesicEngineDGPC, 0)

} // namespace lagrange::geodesic
