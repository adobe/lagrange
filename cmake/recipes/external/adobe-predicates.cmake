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
if(TARGET adobe::predicates)
    return()
endif()

message(STATUS "Third-party: creating target 'adobe::predicates'")

include(CPM)
CPMAddPackage(
    NAME adobe-predicates
    GIT_REPOSITORY https://github.com/adobe/predicates.git
    GIT_TAG 265a987cb23dd8a1c333564934f0631752fbaa91
)
