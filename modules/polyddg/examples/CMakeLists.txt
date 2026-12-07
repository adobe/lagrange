#
# Copyright 2026 Adobe. All rights reserved.
# This file is licensed to you under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License. You may obtain a copy
# of the License at http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software distributed under
# the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR REPRESENTATIONS
# OF ANY KIND, either express or implied. See the License for the specific language
# governing permissions and limitations under the License.
#
lagrange_include_modules(io polyscope solver)

lagrange_add_example(hodge_decomposition hodge_decomposition.cpp)
target_link_libraries(hodge_decomposition lagrange::polyddg lagrange::io lagrange::polyscope CLI11::CLI11)

lagrange_add_example(laplacian_eigenmodes laplacian_eigenmodes.cpp)
target_link_libraries(laplacian_eigenmodes lagrange::polyddg lagrange::solver lagrange::io lagrange::polyscope CLI11::CLI11)
