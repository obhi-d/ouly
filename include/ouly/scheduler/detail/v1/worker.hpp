// SPDX-License-Identifier: MIT

#pragma once

#include "ouly/scheduler/detail/owned_array.hpp"
#include "ouly/scheduler/v1/task_context.hpp"
#include "ouly/scheduler/worker_structs.hpp"
#include <cstdint>

namespace ouly::detail::v1
{
// Cache-aligned worker structure optimized for memory access patterns
struct worker
{
  // Context per work group - accessed during work execution
  // Pointer is stable, actual contexts allocated separately for better locality
  ouly::detail::owned_array<ouly::v1::task_context> contexts_;

  worker_id id_                  = worker_id{0};
  worker_id min_steal_friend_id_ = worker_id{0};
  worker_id max_steal_friend_id_ = worker_id{0};

  // Per-worker adaptive backoff counter for busy-wait
  uint32_t busy_backoff_ = 0;

  ouly::v1::task_context* current_context_ = nullptr;

  // No local queues needed - work is organized per workgroup per worker
  // This eliminates the complexity of multiple queue types and work validation
};

} // namespace ouly::detail::v1
