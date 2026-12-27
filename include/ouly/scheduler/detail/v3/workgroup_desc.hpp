// SPDX-License-Identifier: MIT
#pragma once

#include <cstdint>

namespace ouly::detail::v3
{
static constexpr uint32_t max_workgroup = 32; // Maximum number of workgroups supported

/**
 * @brief Description of a workgroup, captured before begin_execution() freezes the layout.
 */
struct workgroup_desc
{
  uint32_t start_        = 0;
  uint32_t thread_count_ = 0;
  uint32_t priority_     = 0;
};

} // namespace ouly::detail::v3
