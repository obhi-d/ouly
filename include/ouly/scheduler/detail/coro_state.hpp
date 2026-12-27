// SPDX-License-Identifier: MIT
#pragma once

#include "ouly/scheduler/worker_structs.hpp"

#include <atomic>
#include <coroutine>
#include <utility>

namespace ouly::detail
{

inline auto completed_sentinel() noexcept -> std::coroutine_handle<>
{
  return std::noop_coroutine();
}

struct coro_state
{
  using continuation_dispatch = auto (*)(std::coroutine_handle<>) noexcept -> std::coroutine_handle<>;

  // The address of a std::coroutine_handle<>, because std::atomic of a class is costly to instantiate
  std::atomic<void*>                 continuation_{nullptr};
  std::atomic_bool                   started_{false};
  std::atomic<continuation_dispatch> continuation_dispatch_{nullptr};
  workgroup_id                       resume_group_;
  bool                               detached_ = false;
};

template <TaskContext WC>
struct coroutine_context_slot
{
  inline static thread_local WC const* current = nullptr;
};

template <TaskContext WC>
class coroutine_context_guard
{
public:
  explicit coroutine_context_guard(WC const& ctx) noexcept
      : previous_(std::exchange(coroutine_context_slot<WC>::current, &ctx))
  {}

  coroutine_context_guard(coroutine_context_guard const&) = default;
  coroutine_context_guard(coroutine_context_guard&& other) noexcept : previous_(std::exchange(other.previous_, nullptr))
  {}
  auto operator=(coroutine_context_guard const&) -> coroutine_context_guard& = default;
  auto operator=(coroutine_context_guard&& other) noexcept -> coroutine_context_guard&

  {
    previous_ = std::exchange(other.previous_, nullptr);
  }

  ~coroutine_context_guard() noexcept
  {
    coroutine_context_slot<WC>::current = previous_;
  }

private:
  WC const* previous_ = nullptr;
};
} // namespace ouly::detail
