#
# Copyright 2023 Adobe. All rights reserved.
# This file is licensed to you under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License. You may obtain a copy
# of the License at http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software distributed under
# the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR REPRESENTATIONS
# OF ANY KIND, either express or implied. See the License for the specific language
# governing permissions and limitations under the License.
#
if (TARGET geometry-central::geometry-central)
    return()
endif()

# Include dependencies before geometry-central tries to find them.
lagrange_find_package(happly REQUIRED)
lagrange_find_package(nanoflann REQUIRED)
lagrange_find_package(nanort REQUIRED)
lagrange_find_package(Eigen3 REQUIRED GLOBAL)

message(STATUS "Third-party (external): creating target 'geometry-central::geometry-central'")

# TODO: Patch upstream geometry-central to use the correct nanoflann::nanoflann target name
if(NOT TARGET nanoflann)
    add_library(nanoflann ALIAS nanoflann::nanoflann)
endif()

include(CPM)
block()
    if(WIN32)
        # Auto-exported vtables need dllimport in geometry-central's delegating constructors.
        set(BUILD_SHARED_LIBS OFF)
    endif()
    CPMAddPackage(
        NAME geometry-central
        GITHUB_REPOSITORY nmwsharp/geometry-central
        GIT_TAG 019669ddabda05e0f71fa3587cfb3c1dadf19cb8
    )
endblock()

set_target_properties(geometry-central PROPERTIES FOLDER third_party)
add_library(geometry-central::geometry-central ALIAS geometry-central)
set_target_properties(geometry-central PROPERTIES POSITION_INDEPENDENT_CODE ON)

if("${CMAKE_CXX_COMPILER_ID}" STREQUAL "AppleClang" OR
    "${CMAKE_CXX_COMPILER_ID}" STREQUAL "Clang")
    target_compile_options(geometry-central PRIVATE
        "-Wno-deprecated-declarations"
    )
endif()
