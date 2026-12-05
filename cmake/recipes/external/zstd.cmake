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
if(TARGET zstd::libzstd)
    return()
endif()

message(STATUS "Third-party (external): creating target 'zstd::libzstd'")

set(_zstd_multithread ON)
if(ANDROID)
    set(_zstd_multithread OFF)
elseif(EMSCRIPTEN)
    set(_zstd_multithread ${LAGRANGE_USE_WASM_THREADS})
endif()

include(CPM)
CPMAddPackage(
    NAME zstd
    GITHUB_REPOSITORY facebook/zstd
    GIT_TAG f8745da6ff1ad1e7bab384bd1f9d742439278e99 # v1.5.7
    SOURCE_SUBDIR build/cmake
    OPTIONS
        "ZSTD_BUILD_SHARED OFF"
        "ZSTD_BUILD_PROGRAMS OFF"
        "ZSTD_BUILD_TESTS OFF"
        "ZSTD_BUILD_CONTRIB OFF"
        "ZSTD_MULTITHREAD_SUPPORT ${_zstd_multithread}"
)

if(NOT TARGET zstd::libzstd)
    if(TARGET libzstd_static)
        add_library(zstd::libzstd ALIAS libzstd_static)
    elseif(TARGET libzstd_shared)
        add_library(zstd::libzstd ALIAS libzstd_shared)
    endif()
endif()

foreach(name IN ITEMS libzstd_static libzstd_shared uninstall clean-all)
    if(TARGET ${name})
        set_target_properties(${name} PROPERTIES FOLDER "third_party")
    endif()
endforeach()
