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

# 1. define module
lagrange_add_module()

# 2. dependencies
include(cista)
lagrange_find_package(zstd CONFIG REQUIRED GLOBAL)
lagrange_include_modules(fs scene)
target_link_libraries(lagrange_serialization2
    PUBLIC
        lagrange::core
        lagrange::fs
        lagrange::scene
    PRIVATE
        cista::cista
        zstd::libzstd
)

# 3. python binding
if(LAGRANGE_BINDINGS_PYTHON)
    add_subdirectory(python)
endif()

# 4. unit tests
if(LAGRANGE_UNIT_TESTS)
    add_subdirectory(tests)
endif()

if(LAGRANGE_BINDINGS_JS)
    add_subdirectory(js)
endif()
