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
if (TARGET probabilistic_quadrics::probabilistic_quadrics)
    return()
endif()

message(STATUS "Third-party: creating target 'probabilistic_quadrics::probabilistic_quadrics'")

include(CPM)
CPMAddPackage(
    NAME probabilistic_quadrics
    GITHUB_REPOSITORY Philip-Trettner/probabilistic-quadrics
    GIT_TAG 0f742cc0c6fa4adb6c3ac897f3cfc9fc80f8e57e
)

add_library(probabilistic_quadrics INTERFACE)
add_library(probabilistic_quadrics::probabilistic_quadrics ALIAS probabilistic_quadrics)

include(GNUInstallDirs)
target_include_directories(probabilistic_quadrics INTERFACE
    $<BUILD_INTERFACE:${probabilistic_quadrics_SOURCE_DIR}>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

target_compile_features(probabilistic_quadrics INTERFACE cxx_std_17)
set_target_properties(probabilistic_quadrics PROPERTIES FOLDER third_party)

# Install rules
set(CMAKE_INSTALL_DEFAULT_COMPONENT_NAME pq)
install(DIRECTORY ${EIGEN_INCLUDE_DIRS} DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(TARGETS probabilistic_quadrics EXPORT PQ_Targets)
install(EXPORT PQ_Targets DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/pq NAMESPACE probabilistic_quadrics::)
