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
function(lagrange_add_python_binding)
    cmake_parse_arguments(PARSE_ARGV 0 ARG "" "PYTHON_NAME" "")

    # Retrieve module name
    get_filename_component(module_path "${CMAKE_CURRENT_SOURCE_DIR}/.." REALPATH)
    get_filename_component(module_name "${module_path}" NAME)

    # Create the lagrange_python aggregate target on first use.
    if(NOT TARGET lagrange_python)
        get_property(lagrange_module_path GLOBAL PROPERTY __lagrange_module_path)
        get_property(lagrange_source_dir GLOBAL PROPERTY __lagrange_source_dir)
        get_property(lagrange_binary_dir GLOBAL PROPERTY __lagrange_binary_dir)
        set(CMAKE_MODULE_PATH ${lagrange_module_path})
        add_subdirectory(
            ${lagrange_source_dir}/bindings/python
            ${lagrange_binary_dir}/bindings/lagrange_python
        )
    endif()

    # Create interface target for python binding.
    file(GLOB_RECURSE SRC_FILES "*.cpp" "*.h")
    target_sources(lagrange_python PRIVATE ${SRC_FILES})
    target_link_libraries(lagrange_python PRIVATE lagrange::${module_name})
    target_include_directories(lagrange_python PRIVATE
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)

    # Add scripts if any
    if(SKBUILD)
        if (EXISTS ${CMAKE_CURRENT_LIST_DIR}/scripts)
            message(STATUS "Adding scripts for module ${module_name}")
            message(STATUS ${SKBUILD_SCRIPTS_DIR})
            file(GLOB_RECURSE SCRIPTS ${CMAKE_CURRENT_LIST_DIR}/scripts/*.py)
            install(PROGRAMS ${SCRIPTS}
                DESTINATION ${SKBUILD_SCRIPTS_DIR}
                COMPONENT Lagrange_Python_Runtime
            )
        endif()
    endif()

    # Keep track of active modules
    set_property(TARGET lagrange_python APPEND PROPERTY LAGRANGE_ACTIVE_MODULES ${module_name})

    # Optional: override the Python submodule name (e.g. expose "serialization2" as "serialization")
    if(ARG_PYTHON_NAME)
        set_property(TARGET lagrange_python PROPERTY LAGRANGE_PYTHON_NAME_${module_name} ${ARG_PYTHON_NAME})
    endif()
endfunction()
