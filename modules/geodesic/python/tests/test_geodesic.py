#
# Copyright 2025 Adobe. All rights reserved.
# This file is licensed to you under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License. You may obtain a copy
# of the License at http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software distributed under
# the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR REPRESENTATIONS
# OF ANY KIND, either express or implied. See the License for the specific language
# governing permissions and limitations under the License.
#
import lagrange

import numpy as np
import pytest


class TestDGPCEngine:
    def test_single_source(self, single_triangle):
        assert not single_triangle.has_attribute("@geodesic_distance")
        assert not single_triangle.has_attribute("@polar_angle")
        engine = lagrange.geodesic.GeodesicEngineDGPC(single_triangle)
        dist_id, angle_id = engine.single_source_geodesic(
            source_facet_id=0,
            source_facet_bc=[0.3, 0.3],
        )
        assert single_triangle.has_attribute("@geodesic_distance")
        assert single_triangle.has_attribute("@polar_angle")
        assert single_triangle.get_attribute_id("@geodesic_distance") == dist_id
        assert single_triangle.get_attribute_id("@polar_angle") == angle_id

    def test_point_to_point(self, single_triangle):
        assert not single_triangle.has_attribute("@geodesic_distance")
        assert not single_triangle.has_attribute("@polar_angle")
        engine = lagrange.geodesic.GeodesicEngineDGPC(single_triangle)
        distance = engine.point_to_point_geodesic(
            source_facet_id=0,
            source_facet_bc=[0.3, 0.3],
            target_facet_id=0,
            target_facet_bc=[0.6, 0.2],
        )
        assert single_triangle.has_attribute("@geodesic_distance")
        assert distance >= 0.0

    @pytest.mark.parametrize(
        "mollification,relative,epsilon",
        [(1e-6, True, 0), (None, True, 0), (3, False, 1), (3, True, 10)],
    )
    def test_mollification_options(self, mollification, relative, epsilon):
        mesh = lagrange.SurfaceMesh()
        mesh.add_vertices(np.array([[0, 0, 0], [4, 0, 0], [0, 3, 0]], dtype=float))
        mesh.add_triangle(0, 1, 2)
        engine = lagrange.geodesic.GeodesicEngineDGPC(
            mesh, mollification=mollification, relative=relative
        )
        dist_id, _ = engine.single_source_geodesic(source_facet_id=0, source_facet_bc=[0, 0])
        np.testing.assert_allclose(
            mesh.attribute(dist_id).data.ravel(), [0, 4 + epsilon, 3 + epsilon]
        )

    @pytest.mark.parametrize("margin", [-1, np.inf, np.nan])
    def test_invalid_mollification(self, single_triangle, margin):
        with pytest.raises(RuntimeError, match="margin"):
            lagrange.geodesic.GeodesicEngineDGPC(single_triangle, mollification=margin)

    @pytest.mark.parametrize("point", [[0, 1, 0], [0.5, 0.5, 0], [0.5, 0.5, 1e-14]])
    @pytest.mark.parametrize("source_facet", [0, 1])
    @pytest.mark.parametrize("bc", [[0.3, 0.3], [0, 0], [0.5, 0.5]])
    def test_degenerate_triangles(self, point, source_facet, bc):
        mesh = lagrange.SurfaceMesh()
        positions = np.array([[0, 0, 0], [1, 0, 0], [0, 1, 0], point], dtype=float)
        mesh.add_vertices(positions)
        mesh.add_triangle(0, 1, 2)
        mesh.add_triangle(1, 3, 2)
        engine = lagrange.geodesic.GeodesicEngineDGPC(mesh)
        dist_id, angle_id = engine.single_source_geodesic(
            source_facet_id=source_facet, source_facet_bc=bc
        )
        distances = mesh.attribute(dist_id).data
        assert np.all(np.isfinite(distances))
        assert np.all(distances >= 0)
        assert np.all(np.isfinite(mesh.attribute(angle_id).data))
        np.testing.assert_array_equal(mesh.vertices, positions)

    @pytest.mark.parametrize("mollification,relative", [(None, True), (3, False), (3, True)])
    @pytest.mark.parametrize("seed", [0, 1, 2])
    @pytest.mark.parametrize("reference", [[0, 1, 0], [0, 0, 1]])
    def test_vertex_source_angle_continuity(self, mollification, relative, seed, reference):
        mesh = lagrange.SurfaceMesh()
        mesh.add_vertices(np.array([[0, 0, 0], [4, 0, 0], [0, 3, 0]], dtype=float))
        mesh.add_triangle(0, 1, 2)
        engine = lagrange.geodesic.GeodesicEngineDGPC(
            mesh, mollification=mollification, relative=relative
        )
        bc = [0.0] * 3
        bc[seed] = 1.0
        dist_id, angle_id = engine.single_source_geodesic(
            source_facet_id=0, source_facet_bc=bc[1:], ref_dir=reference
        )
        vertex_angles = mesh.attribute(angle_id).data.ravel().copy()
        vertex_distances = mesh.attribute(dist_id).data.ravel().copy()
        bc = [1e-8] * 3
        bc[seed] = 1 - 2e-8
        engine.single_source_geodesic(source_facet_id=0, source_facet_bc=bc[1:], ref_dir=reference)
        mask = np.arange(3) != seed
        differences = mesh.attribute(angle_id).data.ravel() - vertex_angles
        wrapped = np.arctan2(np.sin(differences), np.cos(differences))
        np.testing.assert_allclose(wrapped[mask], 0, atol=1e-6)
        np.testing.assert_allclose(
            mesh.attribute(dist_id).data.ravel()[mask], vertex_distances[mask], atol=2e-6
        )


class TestHeatEngine:
    def test_single_source(self, single_triangle):
        assert not single_triangle.has_attribute("@geodesic_distance")
        assert not single_triangle.has_attribute("@polar_angle")
        engine = lagrange.geodesic.GeodesicEngineHeat(single_triangle)
        dist_id = engine.single_source_geodesic(
            source_facet_id=0,
            source_facet_bc=[0.3, 0.3],
        )
        assert single_triangle.has_attribute("@geodesic_distance")
        assert not single_triangle.has_attribute("@polar_angle")
        assert single_triangle.get_attribute_id("@geodesic_distance") == dist_id

    def test_point_to_point(self, single_triangle):
        assert not single_triangle.has_attribute("@geodesic_distance")
        assert not single_triangle.has_attribute("@polar_angle")
        engine = lagrange.geodesic.GeodesicEngineHeat(single_triangle)
        distance = engine.point_to_point_geodesic(
            source_facet_id=0,
            source_facet_bc=[0.3, 0.3],
            target_facet_id=0,
            target_facet_bc=[0.6, 0.2],
        )
        assert single_triangle.has_attribute("@geodesic_distance")
        assert distance >= 0.0


class TestMMPEngine:
    def test_single_source(self, single_triangle):
        assert not single_triangle.has_attribute("@geodesic_distance")
        assert not single_triangle.has_attribute("@polar_angle")
        engine = lagrange.geodesic.GeodesicEngineMMP(single_triangle)
        dist_id = engine.single_source_geodesic(
            source_facet_id=0,
            source_facet_bc=[0.3, 0.3],
        )
        assert single_triangle.has_attribute("@geodesic_distance")
        assert not single_triangle.has_attribute("@polar_angle")
        assert single_triangle.get_attribute_id("@geodesic_distance") == dist_id

    def test_point_to_point(self, single_triangle):
        assert not single_triangle.has_attribute("@geodesic_distance")
        assert not single_triangle.has_attribute("@polar_angle")
        engine = lagrange.geodesic.GeodesicEngineMMP(single_triangle)
        distance = engine.point_to_point_geodesic(
            source_facet_id=0,
            source_facet_bc=[0.3, 0.3],
            target_facet_id=0,
            target_facet_bc=[0.6, 0.2],
        )
        assert single_triangle.has_attribute("@geodesic_distance")
        assert distance >= 0.0

    def test_multi_source(self, single_triangle):
        engine = lagrange.geodesic.GeodesicEngineMMP(single_triangle)
        dist_id = engine.multi_source_geodesic(source_vertices=[0, 1])
        dist = single_triangle.attribute(dist_id).data
        assert dist[0] == 0.0
        assert dist[1] == 0.0
        assert dist[2] > 0.0

    def test_point_to_point_path(self, single_triangle):
        engine = lagrange.geodesic.GeodesicEngineMMP(single_triangle)
        points, facet_ids = engine.point_to_point_geodesic_path(
            source_facet_id=0,
            source_facet_bc=[0.3, 0.3],
            target_facet_id=0,
            target_facet_bc=[0.6, 0.2],
        )
        assert len(points) >= 2  # At least source and target
        assert all(len(p) == 3 for p in points)  # Each point is 3D
        assert len(facet_ids) == len(points) - 1  # One facet per segment


class TestFlipEngine:
    def test_point_to_point(self, single_triangle):
        engine = lagrange.geodesic.GeodesicEngineFlip(single_triangle)
        distance = engine.point_to_point_geodesic(
            source_facet_id=0,
            source_facet_bc=[0.3, 0.3],
            target_facet_id=0,
            target_facet_bc=[0.6, 0.2],
        )
        assert distance >= 0.0

    def test_point_to_point_path(self, single_triangle):
        engine = lagrange.geodesic.GeodesicEngineFlip(single_triangle)
        points, facet_ids = engine.point_to_point_geodesic_path(
            source_facet_id=0,
            source_facet_bc=[0.3, 0.3],
            target_facet_id=0,
            target_facet_bc=[0.6, 0.2],
        )
        assert len(points) >= 2
        assert all(len(p) == 3 for p in points)
        assert len(facet_ids) == len(points) - 1

    def test_point_to_point_on_sphere(self, sphere_mesh):
        engine = lagrange.geodesic.GeodesicEngineFlip(sphere_mesh)
        distance = engine.point_to_point_geodesic(
            source_facet_id=0,
            source_facet_bc=[0.33, 0.33],
            target_facet_id=50,
            target_facet_bc=[0.33, 0.33],
        )
        assert distance > 0.0


class TestSphereGeodesic:
    """
    Test geodesic distances on a sphere.

    For a sphere of radius r, the relationship between Euclidean distance d_E
    and geodesic distance d_G is:

        d_G = 2 * r * arcsin(d_E / (2 * r))

    This test verifies this mathematical relationship.
    """

    def test_geodesic_distance_on_sphere(self, sphere_mesh):
        """
        Test that geodesic distance on a sphere matches the theoretical formula.

        The geodesic distance should satisfy:
            d_geodesic = 2 * r * arcsin(d_euclidean / (2 * r))

        And the bounds:
            d_euclidean <= d_geodesic <= pi * r
        """
        radius = 10.0

        # Create MMP engine
        engine = lagrange.geodesic.GeodesicEngineMMP(sphere_mesh)

        # Test with several pairs of points
        test_cases = [
            # (source_facet, target_facet) - different locations on sphere
            (0, 10),  # Nearby points
            (0, 50),  # Medium distance
            (0, 100),  # Larger distance
        ]

        for source_facet, target_facet in test_cases:
            # Compute geodesic distance
            d_geodesic = engine.point_to_point_geodesic(
                source_facet_id=source_facet,
                target_facet_id=target_facet,
                source_facet_bc=[0.33, 0.33],
                target_facet_bc=[0.33, 0.33],
            )

            # Compute Euclidean distance between the same points
            vertices = sphere_mesh.vertices
            facets = sphere_mesh.facets

            # Get barycentric interpolated positions
            source_triangle = facets[source_facet]
            source_pos = (
                (1 - 0.33 - 0.33) * vertices[source_triangle[0]]
                + 0.33 * vertices[source_triangle[1]]
                + 0.33 * vertices[source_triangle[2]]
            )

            target_triangle = facets[target_facet]
            target_pos = (
                (1 - 0.33 - 0.33) * vertices[target_triangle[0]]
                + 0.33 * vertices[target_triangle[1]]
                + 0.33 * vertices[target_triangle[2]]
            )

            d_euclidean = np.linalg.norm(target_pos - source_pos)

            # Theoretical geodesic distance on sphere
            # d_G = 2 * r * arcsin(d_E / (2 * r))
            d_theoretical = 2 * radius * np.arcsin(d_euclidean / (2 * radius))

            # Verify bounds: d_euclidean <= d_geodesic <= pi * r
            assert d_euclidean <= d_geodesic, (
                f"Geodesic shorter than Euclidean: {d_geodesic} < {d_euclidean}"
            )
            assert d_geodesic <= np.pi * radius, (
                f"Geodesic longer than max: {d_geodesic} > {np.pi * radius}"
            )

            # Verify the geodesic distance matches theory
            # Allow some tolerance due to mesh discretization (~5%)
            # Note: The theoretical formula assumes points on an exact sphere, but we're working
            # with a triangulated mesh where barycentric coordinates lie on planar facets.
            # The tolerance accounts for this discretization error.
            tolerance = 0.05 * d_theoretical
            assert np.abs(d_geodesic - d_theoretical) < tolerance, (
                f"Geodesic distance {d_geodesic:.4f} doesn't match theoretical {d_theoretical:.4f} "
                f"(Euclidean: {d_euclidean:.4f}, error: {np.abs(d_geodesic - d_theoretical):.4f})"
            )
