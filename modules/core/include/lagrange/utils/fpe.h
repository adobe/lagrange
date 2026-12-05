/*
 * Copyright 2020 Adobe. All rights reserved.
 * This file is licensed to you under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License. You may obtain a copy
 * of the License at http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software distributed under
 * the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR REPRESENTATIONS
 * OF ANY KIND, either express or implied. See the License for the specific language
 * governing permissions and limitations under the License.
 */
#pragma once

#include <lagrange/api.h>
#include <lagrange/utils/function_ref.h>

namespace lagrange {

/// @addtogroup group-utils-misc
/// @{

///
/// Enable floating-point exceptions (useful for debugging).
///
LA_CORE_API void enable_fpe();

///
/// Disable previously-enabled fpe.
///
LA_CORE_API void disable_fpe();

///
/// Run a function with floating-point exceptions enabled, including on the TBB worker threads it
/// uses, then restore the previous floating-point environment (also if the function throws).
///
/// Unlike calling enable_fpe() and disable_fpe() around the code, the traps do not leak into TBB
/// tasks run after this call, and traps that were already enabled stay enabled.
///
/// @param[in]  func  Function to run with floating-point exceptions enabled.
///
LA_CORE_API void with_fpe(function_ref<void()> func);

/// @}

} // namespace lagrange
