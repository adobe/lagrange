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
if(TARGET tinygltf::tinygltf)
    return()
endif()

message(STATUS "Third-party (external): creating target 'tinygltf::tinygltf'")

include(CPM)
CPMAddPackage(
    NAME tinygltf
    GITHUB_REPOSITORY syoyo/tinygltf
    GIT_TAG 0d9ce1a9561688c6c6e7471430d15a50a0b15f1a # v3.0.1
    DOWNLOAD_ONLY ON
)

add_library(tinygltf STATIC ${tinygltf_SOURCE_DIR}/tiny_gltf_v3.c)
add_library(tinygltf::tinygltf ALIAS tinygltf)
target_compile_features(tinygltf PRIVATE c_std_11)
# Allow embedded buffers beyond TinyGLTF's default 64 MiB JSON string limit.
target_compile_definitions(tinygltf PRIVATE TINYGLTF3_ENABLE_FS TINYGLTF3_MAX_STRING_LENGTH=0)
set_target_properties(tinygltf PROPERTIES FOLDER third_party POSITION_INDEPENDENT_CODE ON)

include(GNUInstallDirs)
target_include_directories(tinygltf PUBLIC
    $<BUILD_INTERFACE:${tinygltf_SOURCE_DIR}>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

set(CMAKE_INSTALL_DEFAULT_COMPONENT_NAME tinygltf)
install(TARGETS tinygltf EXPORT Tinygltf_Targets)
install(EXPORT Tinygltf_Targets DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/tinygltf NAMESPACE tinygltf::)
install(FILES ${tinygltf_SOURCE_DIR}/tiny_gltf_v3.h ${tinygltf_SOURCE_DIR}/tinygltf_json_c.h
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
