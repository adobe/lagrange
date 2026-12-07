#
# Copyright 2022 Adobe. All rights reserved.
# This file is licensed to you under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License. You may obtain a copy
# of the License at http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software distributed under
# the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR REPRESENTATIONS
# OF ANY KIND, either express or implied. See the License for the specific language
# governing permissions and limitations under the License.
#
if(COMMAND nanobind_add_module)
    return()
endif()

message(STATUS "Third-party (external): creating target 'nanobind::nanobind'")

include(CPM)
CPMAddPackage(
    NAME nanobind
    GITHUB_REPOSITORY wjakob/nanobind
    GIT_TAG 68480a9e6883bb1bf65e1925423321e2a89d07f9 # v3.1.0
    DOWNLOAD_ONLY ON
)

include(python)
set(NB_SHARED OFF CACHE INTERNAL "")

# Set this until https://github.com/wjakob/nanobind/issues/1123 is resolved.
set(NB_PY_PATH "${Python_EXECUTABLE}" CACHE INTERNAL "Path to Python executable for nanobind")

# Note that we do not use FetchContent_MakeAvailable here because nanobind's cmake changes
# CMAKE_CXX_FLAGS and attempts to refind python, which can leads to cmake error.
find_package(nanobind PATHS ${nanobind_SOURCE_DIR}/cmake NO_DEFAULT_PATH)
