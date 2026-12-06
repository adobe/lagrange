#
# Copyright 2021 Adobe. All rights reserved.
# This file is licensed to you under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License. You may obtain a copy
# of the License at http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software distributed under
# the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR REPRESENTATIONS
# OF ANY KIND, either express or implied. See the License for the specific language
# governing permissions and limitations under the License.
#
if(TARGET OpenVDB::openvdb)
    return()
endif()

message(STATUS "Third-party (external): creating target 'OpenVDB::openvdb'")

if(WIN32)
    # On Windows, prefer shared lib for OpenVDB, otherwise we can run into
    # linking error LNK1248 in Debug mode (due to lib size exceeding 4GB).
    option(OPENVDB_CORE_SHARED "" ON)
    option(OPENVDB_CORE_STATIC "" OFF)
else()
    option(OPENVDB_CORE_SHARED "" OFF)
    option(OPENVDB_CORE_STATIC "" ON)
endif()
option(OPENVDB_BUILD_CORE "" ON)
option(OPENVDB_BUILD_BINARIES "" OFF)
option(OPENVDB_ENABLE_RPATH "" OFF)
option(USE_NANOVDB "" ON)
option(NANOVDB_BUILD_TOOLS "" OFF)
option(NANOVDB_USE_BLOSC "" ON)
option(NANOVDB_USE_OPENVDB "" ON)
option(NANOVDB_USE_TBB "" ON)
option(NANOVDB_USE_ZLIB "" ON)

# option(USE_EXPLICIT_INSTANTIATION "" ON)

include(CMakeDependentOption)
cmake_dependent_option(OPENVDB_INSTALL_CMAKE_MODULES "" OFF "OPENVDB_BUILD_CORE" OFF)

option(USE_ZLIB "" ON)
option(USE_ZSTD "" ON)
option(USE_EXR "" OFF)
option(USE_CCACHE "" OFF)
option(USE_STATIC_DEPENDENCIES "" OFF)
option(DISABLE_CMAKE_SEARCH_PATHS "" ON)
option(DISABLE_DEPENDENCY_VERSION_CHECKS "" ON)
option(USE_PKGCONFIG "" OFF)
option(OPENVDB_ENABLE_UNINSTALL "Adds a CMake uninstall target." OFF)
option(OPENVDB_FUTURE_DEPRECATION "Generate messages for upcoming deprecation" OFF)

if(NOT CMAKE_MSVC_RUNTIME_LIBRARY)
    # Workaround https://github.com/AcademySoftwareFoundation/openvdb/issues/1131
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
endif()

# Note: OpenVDB will link against TBB::tbbmalloc or TBB::tbbmalloc_proxy if available.
# We may want to use that in our host application to improve performances.
# set(CONCURRENT_MALLOC Auto CACHE STRING "")

# We want to compile OpenVDB with TBB support, so we need to overwrite OpenVDB's
# `find_package()` and provide variables. The following discussion provide some
# context on how to achieve this:
# - https://gitlab.kitware.com/cmake/cmake/issues/17735
# - https://crascit.com/2018/09/14/do-not-redefine-cmake-commands/
function(openvdb_import_target)
    macro(push_variable var value)
        if(DEFINED CACHE{${var}})
            set(OPENVDB_OLD_${var}_VALUE "${${var}}")
            set(OPENVDB_OLD_${var}_TYPE CACHE_TYPE)
        elseif(DEFINED ${var})
            set(OPENVDB_OLD_${var}_VALUE "${${var}}")
            set(OPENVDB_OLD_${var}_TYPE NORMAL_TYPE)
        else()
            set(OPENVDB_OLD_${var}_TYPE NONE_TYPE)
        endif()
        set(${var} "${value}")
    endmacro()

    macro(pop_variable var)
        if(OPENVDB_OLD_${var}_TYPE STREQUAL CACHE_TYPE)
            set(${var} "${OPENVDB_OLD_${var}_VALUE}" CACHE PATH "" FORCE)
        elseif(OPENVDB_OLD_${var}_TYPE STREQUAL NORMAL_TYPE)
            unset(${var} CACHE)
            set(${var} "${OPENVDB_OLD_${var}_VALUE}")
        elseif(OPENVDB_OLD_${var}_TYPE STREQUAL NONE_TYPE)
            unset(${var} CACHE)
        else()
            message(FATAL_ERROR "Trying to pop a variable that has not been pushed: ${var}")
        endif()
    endmacro()

    macro(ignore_package NAME)
        set(OPENVDB_DUMMY_DIR "${CMAKE_CURRENT_BINARY_DIR}/openvdb_cmake/${NAME}")
        file(WRITE ${OPENVDB_DUMMY_DIR}/${NAME}Config.cmake "")
        push_variable(${NAME}_DIR ${OPENVDB_DUMMY_DIR})
        push_variable(${NAME}_ROOT ${OPENVDB_DUMMY_DIR})
    endmacro()

    macro(unignore_package NAME)
        pop_variable(${NAME}_DIR)
        pop_variable(${NAME}_ROOT)
    endmacro()

    # Prefer Config mode before Module mode to prevent embree from loading its own FindTBB.cmake
    set(CMAKE_FIND_PACKAGE_PREFER_CONFIG TRUE)

    # Import our own targets
    lagrange_find_package(TBB CONFIG REQUIRED)
    ignore_package(TBB)

    if(USE_ZLIB)
        ignore_package(ZLIB)
        include(miniz)
        if(NOT TARGET ZLIB::ZLIB)
            include(lagrange_alias_target)
            lagrange_alias_target(ZLIB::ZLIB miniz::miniz)
        endif()
    endif()

    if(USE_ZSTD)
        include(zstd)
        ignore_package(Zstd)
        if(NOT TARGET Zstd::zstd)
            include(lagrange_alias_target)
            lagrange_alias_target(Zstd::zstd zstd::libzstd)
        endif()
    endif()

    if(CMAKE_CXX_COMPILER_ID MATCHES "(Clang|GNU)")
        include(CheckCXXCompilerFlag)
        set(flag -Wno-missing-template-arg-list-after-template-kw)
        if(NOT DEFINED IS_SUPPORTED_${flag})
            check_cxx_compiler_flag("${flag}" IS_SUPPORTED_${flag})
        endif()
        if(IS_SUPPORTED_${flag})
            add_compile_options(${flag})
        endif()
    endif()

    if(EMSCRIPTEN)
        add_compile_options(-msimd128)
    endif()

    # Ready to include openvdb CMake
    include(CPM)
    CPMAddPackage(
        NAME openvdb
        GITHUB_REPOSITORY AcademySoftwareFoundation/openvdb
        GIT_TAG f28614d90ce02736865e5db1da10b931f78e67a3 # master after v14.0.0, with PR #2416
        # https://github.com/AcademySoftwareFoundation/openvdb/pull/2439
        # https://github.com/AcademySoftwareFoundation/openvdb/pull/2440
        PATCHES OpenVDB.patch
    )

    unignore_package(TBB)
    if(USE_ZSTD)
        unignore_package(Zstd)
    endif()

    # Limit memory-intensive compilation on constrained CI workers.
    foreach(name IN ITEMS openvdb_static openvdb_shared)
        if(TARGET ${name})
            if(LAGRANGE_LIMIT_GITHUB_ACTIONS_PARALLELISM
                AND CMAKE_SYSTEM_NAME STREQUAL "Linux"
                AND CMAKE_GENERATOR MATCHES "^Ninja")
                set_property(TARGET ${name} PROPERTY JOB_POOL_COMPILE pool-heavy-compile)
            endif()
        endif()
    endforeach()

    # Forward ALIAS target for openvdb
    get_target_property(_aliased openvdb ALIASED_TARGET)
    if(_aliased)
        message(STATUS "Creating 'OpenVDB::openvdb' as a new ALIAS target for '${_aliased}'.")
        add_library(OpenVDB::openvdb ALIAS ${_aliased})
    else()
        add_library(OpenVDB::openvdb ALIAS openvdb)
    endif()
    if(TARGET nanovdb)
        add_library(OpenVDB::nanovdb ALIAS nanovdb)
    endif()

    # Map OpenVDB's zlib calls to the miniz symbols used by Lagrange.
    if(USE_ZLIB AND TARGET miniz::miniz)
        get_target_property(zlib_aliased ZLIB::ZLIB ALIASED_TARGET)
        if(NOT zlib_aliased STREQUAL "miniz::miniz")
            message(WARNING "ZLIB::ZLIB did not get aliased to miniz::miniz. OpenVDB may be using your system ZLIB.")
        else()
            FetchContent_GetProperties(miniz)
            file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/include")
            configure_file(${miniz_SOURCE_DIR}/miniz.h ${CMAKE_CURRENT_BINARY_DIR}/include/zlib.h COPYONLY)

            get_target_property(_aliased OpenVDB::openvdb ALIASED_TARGET)
            include(GNUInstallDirs)
            target_include_directories(${_aliased} SYSTEM BEFORE PRIVATE
                $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>)
            if(TARGET nanovdb)
                target_include_directories(nanovdb SYSTEM BEFORE INTERFACE
                    $<BUILD_INTERFACE:${CMAKE_CURRENT_BINARY_DIR}/include>)
                target_link_libraries(nanovdb INTERFACE miniz::miniz)
            endif()
        endif()
    endif()
endfunction()

# Call via a proper function in order to scope variables such as CMAKE_FIND_PACKAGE_PREFER_CONFIG and TBB_DIR
openvdb_import_target()

# Set folders for MSVC
foreach(name IN ITEMS openvdb_static openvdb_shared)
    if(TARGET ${name})
        set_target_properties(${name} PROPERTIES FOLDER third_party)
        set_target_properties(${name} PROPERTIES POSITION_INDEPENDENT_CODE ON)
    endif()
endforeach()
