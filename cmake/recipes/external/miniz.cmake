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
if(TARGET miniz::miniz)
    return()
endif()

message(STATUS "Third-party (external): creating target 'miniz::miniz'")

include(CPM)
CPMAddPackage(
    NAME miniz
    URL https://github.com/richgel999/miniz/releases/download/3.1.2/miniz-3.1.2.zip
    URL_HASH SHA256=f0446d863f9c19926ad9483c523fdc42e42b8d4a6a431d27e09d49c79a140d9a
)
FetchContent_GetProperties(miniz)

add_library(miniz STATIC ${miniz_SOURCE_DIR}/miniz.c)

# Not an alias because libdwarf (included via cpptrace) depends on zlib/miniz and expects
# an imported target (it doesn't define zlib/miniz in its export set for install).
add_library(miniz::miniz IMPORTED INTERFACE GLOBAL)
target_link_libraries(miniz::miniz INTERFACE miniz)

include(GNUInstallDirs)
target_include_directories(miniz PUBLIC
    $<BUILD_INTERFACE:${miniz_SOURCE_DIR}>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

set_target_properties(miniz PROPERTIES FOLDER third_party)
set_target_properties(miniz PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Install rules
set(CMAKE_INSTALL_DEFAULT_COMPONENT_NAME miniz)
install(FILES ${miniz_SOURCE_DIR}/miniz.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(TARGETS miniz EXPORT Miniz_Targets)
install(EXPORT Miniz_Targets DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/miniz NAMESPACE miniz::)
