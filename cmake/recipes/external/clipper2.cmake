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
if(TARGET Clipper2::Clipper2)
    return()
endif()

message(STATUS "Third-party (external): creating target 'Clipper2::Clipper2'")

option(CLIPPER2_UTILS "Build utilities" OFF)
option(CLIPPER2_EXAMPLES "Build examples" OFF)
option(CLIPPER2_TESTS "Build tests" OFF)

include(CPM)
block()
    set(BUILD_SHARED_LIBS OFF)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    CPMAddPackage(
        NAME clipper2
        GITHUB_REPOSITORY AngusJohnson/Clipper2
        GIT_TAG 21ebba05db8894f0c7217ad35ea518080f324946 # Clipper2_2.0.1
        SOURCE_SUBDIR CPP
    )
endblock()

add_library(Clipper2::Clipper2 ALIAS Clipper2)

include(GNUInstallDirs)
target_include_directories(Clipper2 PUBLIC
    $<BUILD_INTERFACE:${Clipper2_SOURCE_DIR}/Clipper2Lib/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

set_target_properties(Clipper2 PROPERTIES FOLDER third_party)
set_target_properties(Clipper2Z PROPERTIES FOLDER third_party)

# Clipper2 2.0.1 builds with -Werror and reads an uninitialized error code (fixed upstream in 6a36be1c8).
# TODO: Remove this flag once Clipper2 is upgraded past 2.0.1.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    foreach(name IN ITEMS Clipper2 Clipper2Z)
        target_compile_options(${name} PRIVATE -Wno-error=maybe-uninitialized)
    endforeach()
endif()
