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
function(lagrange_find_package name)

    # Package which may be found via find_package() when LAGRANGE_USE_FIND_PACKAGE is ON
    set(maybe_external_packages
        algcmake
        Boost
        Eigen3
        embree
        MKL
        nanoflann
        NanoSVG
        OpenSubdiv
        OpenVDB
        # pxr
        span-lite
        spdlog
        spectra
        TBB
        zstd
    )

    # Import all targets found below globally: third-party projects (e.g. optimtools) guard on
    # if(TARGET TBB::tbb) and would otherwise build their own copy of the dependency from source.
    set(CMAKE_FIND_PACKAGE_TARGETS_GLOBAL ON)

    # Defer to find_package() if desired. In the future we will switch to a dependency provider.
    if(LAGRANGE_USE_FIND_PACKAGE AND ${name} IN_LIST maybe_external_packages)
        if(${name} STREQUAL TBB)
            find_package(${name} ${ARGN})
            # TODO: Move that to our vcpkg port?
            target_compile_definitions(TBB::tbb INTERFACE __TBB_NO_IMPLICIT_LINKAGE=1)
        elseif(${name} STREQUAL OpenVDB)
            find_package(${name} ${ARGN})
            # https://github.com/AcademySoftwareFoundation/openvdb/issues/1630
            if(NOT BUILD_SHARED_LIBS)
                find_package(blosc CONFIG REQUIRED)
                find_package(ZLIB REQUIRED)
                target_link_libraries(OpenVDB::openvdb INTERFACE blosc_static ZLIB::ZLIB)
            endif()
        elseif(${name} STREQUAL algcmake)
            find_package(${name} ${ARGN})
            # algcmake is a set of modules included by name; its config extends CMAKE_MODULE_PATH.
            set(CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} PARENT_SCOPE)
        else()
            find_package(${name} ${ARGN})
        endif()
        if(${name} STREQUAL pxr AND NOT TARGET usd::usd)
            add_library(usd::usd ALIAS usd)
            add_library(usd::usdGeom ALIAS usdGeom)
        endif()
        if(${name} STREQUAL embree AND NOT TARGET embree::embree)
            add_library(embree::embree ALIAS embree) # TODO: Fix port instead?
        endif()
        if(${name} STREQUAL OpenSubdiv)
            target_compile_definitions(OpenSubdiv::osdCPU_static INTERFACE _USE_MATH_DEFINES)
        endif()

        # Record the call so the installed package config can re-find this dependency. algcmake
        # only provides CMake modules for building anorigami, so consumers don't need it.
        # REQUIRED and GLOBAL are left to find_dependency() and the consumer.
        if(${name}_FOUND AND NOT ${name} STREQUAL algcmake)
            set(dependency_args_raw ${name} ${ARGN})
            list(REMOVE_ITEM dependency_args_raw REQUIRED GLOBAL)
            set(dependency_args)
            foreach(arg IN LISTS dependency_args_raw)
                if(arg MATCHES "[^A-Za-z0-9_.:/+-]")
                    string(REGEX REPLACE "([\\\\\"$])" "\\\\\\1" arg "${arg}")
                    set(arg "\"${arg}\"")
                endif()
                list(APPEND dependency_args "${arg}")
            endforeach()
            list(JOIN dependency_args " " dependency_args)
            set_property(GLOBAL APPEND PROPERTY LAGRANGE_FIND_DEPENDENCIES
                "find_dependency(${dependency_args})"
            )
        endif()
    elseif(NOT LAGRANGE_FIND_PACKAGE_FALLBACK)
        message(FATAL_ERROR
            "lagrange_find_package(${name}) would include a CPM dependency recipe, but "
            "LAGRANGE_FIND_PACKAGE_FALLBACK is OFF."
        )
    else()
        if(${name} STREQUAL algcmake)
            include(3di/algcmake)
            FetchContent_GetProperties(algcmake)

            list(APPEND CMAKE_MODULE_PATH
                ${algcmake_SOURCE_DIR}
                ${algcmake_SOURCE_DIR}/finds
                ${algcmake_SOURCE_DIR}/modules
            )
            set(CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} PARENT_SCOPE)
        else()
            include(${name})
        endif()
    endif()

endfunction()

# Configure the Lagrange package config file `input` into `output`.
# - Adds the find_dependency() calls recorded by lagrange_find_package(). Only dependencies that
#   were found via find_package() are added; recipe-built dependencies are not.
# - Finds AnorigamiSDK only if lagrange::anorigami is installed.
# Called deferred at the end of the top-level directory, so modules included after Lagrange's own
# CMakeLists.txt (e.g. via lagrange_include_modules()) are covered too. Values are passed as
# arguments since the top-level directory may belong to a parent project.
function(lagrange_configure_package_config input output config_targets_file)
    get_property(dependencies GLOBAL PROPERTY LAGRANGE_FIND_DEPENDENCIES)
    list(REMOVE_DUPLICATES dependencies)
    list(JOIN dependencies "\n" LAGRANGE_CONFIG_FIND_DEPENDENCIES)

    set(LAGRANGE_CONFIG_WITH_ANORIGAMI OFF)
    if(TARGET lagrange_anorigami)
        get_target_property(installed lagrange_anorigami LAGRANGE_MODULE_INSTALL_COMPONENTS)
        if(installed)
            set(LAGRANGE_CONFIG_WITH_ANORIGAMI ON)
        endif()
    endif()

    configure_file("${input}" "${output}" @ONLY)
endfunction()
