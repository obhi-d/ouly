// SPDX-License-Identifier: MIT

#include "ouly/scheduler/v1/scheduler.hpp"
#include "ouly/scheduler/co_task.hpp"
#include "ouly/scheduler/detail/mpmc_ring.hpp"
#include "ouly/scheduler/detail/parking_event.hpp"
#include "ouly/scheduler/detail/pause.hpp"
#include "ouly/scheduler/v1/task_context.hpp"
#include "ouly/scheduler/worker_structs.hpp"
#include "ouly/utility/common.hpp"
#include <array>
#include <atomic>
#include <barrier>
#include <chrono>
#include <cstdint>
#include <latch>
#include <ranges>
#include <semaphore>
#include <span>
#include <utility>

namespace ouly::detail::v1
{
static constexpr uint32_t max_worker_groups = 32;

constexpr auto init_priority_order() noexcept -> std::array<uint8_t, max_worker_groups>
{
  std::array<uint8_t, max_worker_groups> order{};
  order.fill(std::numeric_limits<uint8_t>::max());
  return order;
}

struct group_range
{
  std::array<uint8_t, max_worker_groups> priority_order_ = init_priority_order();
  uint32_t                               count_          = 0;
  uint32_t                               mask_           = 0;

  // Store the range of threads this worker can steal from
  // This represents threads that belong to at least one shared workgroup
  uint32_t steal_range_start_ = 0;
  uint32_t steal_range_end_   = 0;

  // Bitset of threads this worker can steal from (for precise control)
  // Bit i is set if this worker can steal from worker i
  uint64_t steal_mask_ = 0;
};

/// Live counters behind ouly::v1::scheduler_stats; only built and updated with OULY_SCHEDULER_STATS.
struct alignas(ouly::detail::cache_line_size) worker_stats
{
  std::atomic<uint64_t> tasks_executed_{0};
  std::atomic<uint64_t> task_ns_{0};
  std::atomic<uint64_t> failed_scans_{0};
  std::atomic<uint64_t> failed_scan_ns_{0};
  std::atomic<uint64_t> parks_{0};
  std::atomic<uint64_t> park_ns_{0};
  std::atomic<uint64_t> empty_wakes_{0};
  std::atomic<uint64_t> wake_tokens_{0};
};

workgroup::workgroup() noexcept  = default;
workgroup::~workgroup() noexcept = default;

workgroup::workgroup(workgroup&& other) noexcept
    : per_worker_queues_(std::move(other.per_worker_queues_)), thread_count_(other.thread_count_),
      start_thread_idx_(other.start_thread_idx_), end_thread_idx_(other.end_thread_idx_), priority_(other.priority_)
{
  other.thread_count_     = 0;
  other.start_thread_idx_ = 0;
  other.end_thread_idx_   = 0;
  other.priority_         = 0;
}

auto workgroup::operator=(workgroup&& other) noexcept -> workgroup&
{
  if (this != &other)
  {
    // Move all data members
    per_worker_queues_ = std::move(other.per_worker_queues_);
    thread_count_      = other.thread_count_;
    start_thread_idx_  = other.start_thread_idx_;
    end_thread_idx_    = other.end_thread_idx_;
    priority_          = other.priority_;

    // Reset the source object
    other.thread_count_     = 0;
    other.start_thread_idx_ = 0;
    other.end_thread_idx_   = 0;
    other.priority_         = 0;
  }
  return *this;
}

auto workgroup::create_group(uint32_t start, uint32_t count, uint32_t priority) noexcept -> uint32_t
{
  thread_count_     = count;
  start_thread_idx_ = start;
  end_thread_idx_   = start + count;
  priority_         = priority;

  // Allocate per-worker queues for this workgroup
  per_worker_queues_ = ouly::detail::owned_array<mpmc_work_ring>(count);

  return start + count;
}

inline auto workgroup::push_item_to_worker(uint32_t worker_offset, work_item const& item) -> bool
{
  if (worker_offset >= thread_count_)
  {
    return false;
  }

  if (ouly::detail::vector_access(per_worker_queues_, worker_offset).emplace(item))
  {
    // Publish the increase in available work with release semantics so
    // threads performing acquire loads observe the update reliably.
    tally_.fetch_add(1, std::memory_order_release);
    return true;
  }

  return false;
}

inline auto workgroup::pop_item_from_worker(uint32_t worker_offset, work_item& item) const -> bool
{
  if (worker_offset >= thread_count_)
  {
    return false;
  }

  return ouly::detail::vector_access(per_worker_queues_, worker_offset).pop(item);
}

} // namespace ouly::detail::v1

namespace ouly::v1
{

// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
thread_local ouly::detail::v1::worker const* g_worker = nullptr;
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
thread_local ouly::worker_id g_worker_id = {};
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
thread_local uint32_t g_random_seed = 0;

namespace
{
constexpr bool stats_compiled = OULY_SCHEDULER_STATS != 0;

// Nesting depth of tasks on this thread, so a task that helps with other work while it waits is timed once.
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
[[maybe_unused]] thread_local uint32_t g_task_depth = 0;

auto now_ns() noexcept -> uint64_t
{
  return static_cast<uint64_t>(
   std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

[[maybe_unused]] void add(std::atomic<uint64_t>& counter, uint64_t value) noexcept
{
  counter.fetch_add(value, std::memory_order_relaxed);
}
} // namespace

// LCG constants for fast PRNG
static constexpr uint32_t lcg_multiplier    = 1664525U;
static constexpr uint32_t lcg_increment     = 1013904223U;
static constexpr uint32_t initial_seed_mask = 0xAAAAAAAAU;
static constexpr uint32_t lcg_output_shift  = 16U;

static auto update_seed() -> uint32_t;

// Callers reduce the result with `% n`. The low bits of an LCG cycle with a tiny period (bit 0 just
// alternates), and masking the state used to force every result even, so hand out the high bits.
static auto update_seed() -> uint32_t
{
  g_random_seed = (g_random_seed * lcg_multiplier) + lcg_increment;
  return g_random_seed >> lcg_output_shift;
}

auto task_context::this_context::get() noexcept -> task_context const&
{
  return *g_worker->current_context_;
}

auto task_context::this_context::get_worker_id() noexcept -> worker_id
{
  return g_worker_id;
}

// Cache-aligned wake data to prevent false sharing
struct scheduler::wake_data
{
  std::atomic_bool status_{false};
  // Counting on purpose: the wake protocol can leave one stale token behind when a worker
  // finds work during its pre-sleep double-check. A stale token only causes a single spurious
  // wakeup and is consumed by the next acquire.
  ouly::detail::parking_event event_;
};

scheduler::scheduler() noexcept = default;

scheduler::scheduler(scheduler&& other) noexcept
    : worker_count_(other.worker_count_), stop_(other.stop_.load()), workers_(std::move(other.workers_)),
      group_ranges_(std::move(other.group_ranges_)), wake_data_(std::move(other.wake_data_)),
      workgroups_(std::move(other.workgroups_)), threads_(std::move(other.threads_)),
      entry_fn_(std::move(other.entry_fn_))
{
  other.worker_count_ = 0;
}

auto scheduler::operator=(scheduler&& other) noexcept -> scheduler&
{
  if (this != &other)
  {
    workgroups_         = std::move(other.workgroups_);
    workers_            = std::move(other.workers_);
    worker_count_       = other.worker_count_;
    stop_               = other.stop_.load();
    entry_fn_           = std::move(other.entry_fn_);
    group_ranges_       = std::move(other.group_ranges_);
    wake_data_          = std::move(other.wake_data_);
    other.worker_count_ = 0;
  }
  return *this;
}

scheduler::~scheduler() noexcept
{
  if (!stop_.load())
  {
    end_execution();
  }
}

// NOLINTNEXTLINE
inline void scheduler::do_work(workgroup_id id, worker_id thread, ouly::detail::v1::work_item& work) noexcept
{
  auto& worker            = ouly::detail::vector_access(workers_, thread.get_index()).get();
  worker.current_context_ = &ouly::detail::vector_access(worker.contexts_, id.get_index());
  if constexpr (stats_compiled)
  {
    if (g_task_depth++ == 0)
    {
      auto const start = now_ns();
      work(*worker.current_context_);
      auto& stats = ouly::detail::vector_access(stats_, thread.get_index());
      add(stats.task_ns_, now_ns() - start);
      add(stats.tasks_executed_, 1);
    }
    else
    {
      work(*worker.current_context_);
    }
    --g_task_depth;
  }
  else
  {
    work(*worker.current_context_);
  }
  ouly::detail::vector_access(workgroups_, id.get_index()).sink_one_work();
}

auto scheduler::busy_work(worker_id thread) noexcept -> bool
{
  // Optimized work stealing with adaptive attempts
  constexpr uint32_t min_attempts      = 1;
  constexpr uint32_t max_attempts      = 3;
  constexpr uint32_t failure_threshold = 5;

  // Use thread_local failure tracking for better performance
  auto&    worker                = ouly::detail::vector_access(workers_, thread.get_index()).get();
  auto&    local_recent_failures = worker.busy_backoff_;
  uint32_t attempts              = (local_recent_failures > failure_threshold) ? min_attempts : max_attempts;

  // do_work() repoints current_context_ at the executed task's group context; restore the
  // caller's context afterwards so this_context::get() stays correct after nested helping
  // (e.g. inside cooperative_wait or parallel_for).
  auto* preserved_context = worker.current_context_;

  for (uint32_t attempt = 0; attempt < attempts; ++attempt)
  {
    if (work(thread)) [[likely]]
    {
      worker.current_context_ = preserved_context;
      local_recent_failures   = std::max(0U, local_recent_failures - 1);
      return true; // Found and executed work
    }

    // Shorter pause for first attempts, longer for subsequent ones
    if (attempt < attempts - 1)
    {
      ouly::detail::pause_exec();
    }
  }

  // No work found, increment failure count
  local_recent_failures++;
  return false;
}

void scheduler::run_worker(worker_id thread, scheduler_worker_entry entry)
{
  g_worker    = &ouly::detail::vector_access(workers_, thread.get_index()).get();
  g_worker_id = thread;

  // LCG constants for fast PRNG

  // Random seed for randomized stealing - use thread index and a simple counter for variety
  g_random_seed = thread.get_index() ^ initial_seed_mask;

  entry(worker_id(thread.get_index()));
  entry = {};

  [[maybe_unused]] bool woken = false; // only the statistics read it
  while (!stop_.load(std::memory_order_acquire))
  {
    [[maybe_unused]] bool found_work = false;
    while (work(thread))
    {
      found_work = true;
    }
    if constexpr (stats_compiled)
    {
      if (woken && !found_work)
      {
        add(ouly::detail::vector_access(stats_, thread.get_index()).empty_wakes_, 1);
      }
    }
    woken = false;

    if (!announce_park(thread))
    {
      continue;
    }
    if (stop_.load(std::memory_order_acquire))
    {
      break;
    }
    park(thread);
    woken = true;
  }

  g_worker    = nullptr;
  g_worker_id = {};

  // Notify that this worker has finished execution
  finished_.fetch_add(1, std::memory_order_release);
}

inline auto scheduler::work(worker_id thread) noexcept -> bool
{
  ouly::detail::v1::work_item available_work{ouly::detail::v1::work_item::noinit};

  uint64_t const scan_start = stats_compiled ? now_ns() : 0;
  auto           id         = get_work(thread, available_work);
  if (!id)
  {
    if constexpr (stats_compiled)
    {
      auto& stats = ouly::detail::vector_access(stats_, thread.get_index());
      add(stats.failed_scan_ns_, now_ns() - scan_start);
      add(stats.failed_scans_, 1);
    }
    return false;
  }
  OULY_ASSERT(&ouly::detail::vector_access(ouly::detail::vector_access(workers_, thread.get_index()).get().contexts_,
                                           id.get_index())
                .get_scheduler() == this);
  OULY_ASSERT(available_work);
  do_work(id, thread, available_work);
  return true;
}

namespace detail
{
// Adaptive work stealing strategy to reduce contention
class adaptive_work_stealer
{
private:
  thread_local static uint32_t recent_failures;
  thread_local static uint32_t success_streak;

public:
  static void record_success() noexcept
  {
    success_streak++;
    recent_failures = std::max(0U, recent_failures - 2); // Decay failure count
  }

  static void record_failure() noexcept
  {
    recent_failures++;
    success_streak = 0;
  }

  static auto get_adaptive_delay() noexcept -> uint32_t
  {
    constexpr uint32_t max_base_delay  = 64U;
    constexpr uint32_t max_total_delay = 256U;

    // Exponential backoff based on recent failures, capped at reasonable maximum
    uint32_t base_delay = std::min(recent_failures * 2, max_base_delay);
    return std::min(base_delay, max_total_delay);
  }

  static auto should_yield() noexcept -> bool
  {
    constexpr uint32_t high_failure_threshold   = 10;
    constexpr uint32_t medium_failure_threshold = 5;

    return recent_failures > high_failure_threshold ||
           (recent_failures > medium_failure_threshold && success_streak == 0);
  }
};

thread_local uint32_t adaptive_work_stealer::recent_failures = 0;
thread_local uint32_t adaptive_work_stealer::success_streak  = 0;
} // namespace detail

// NOLINTNEXTLINE
auto scheduler::get_work(worker_id thread, ouly::detail::v1::work_item& work) noexcept -> workgroup_id
{
  auto& range = ouly::detail::vector_access(group_ranges_, thread.get_index());

  // Check workgroups in priority order - each worker's queue within each workgroup
  for (uint32_t i = 0; i < range.count_; ++i)
  {
    uint32_t group_idx = ouly::detail::vector_access(range.priority_order_, i);
    auto&    workgroup = ouly::detail::vector_access(workgroups_, group_idx);

    // Calculate this worker's offset within the workgroup
    uint32_t worker_offset = thread.get_index() - workgroup.start_thread_idx_;

    // First, try to get work from this worker's own queue in this workgroup
    if (workgroup.pop_item_from_worker(worker_offset, work)) [[likely]]
    {
      detail::adaptive_work_stealer::record_success();
      return workgroup_id{group_idx};
    }

    // First try nearby workers (cache-friendly)
    for (uint32_t distance = 1; distance <= workgroup.thread_count_ / 2; ++distance)
    {
      // Try both directions from starting point
      for (int32_t direction = -1; direction <= 1; direction += 2)
      {
        auto offset_calc = static_cast<int32_t>(thread.get_index()) + (direction * static_cast<int32_t>(distance));
        auto target_worker_offset = static_cast<uint32_t>(
         (offset_calc + static_cast<int32_t>(workgroup.thread_count_)) % static_cast<int32_t>(workgroup.thread_count_));

        // Don't steal from ourselves
        if (target_worker_offset == worker_offset)
        {
          continue;
        }

        if (workgroup.pop_item_from_worker(target_worker_offset, work)) [[likely]]
        {
          detail::adaptive_work_stealer::record_success();
          return workgroup_id{group_idx};
        }
      }
    }

    // Then try to steal from other workers' queues within this workgroup
    // Start with adjacent workers for better cache locality
    uint32_t start_steal_offset = update_seed() % workgroup.thread_count_;

    // If nearby stealing failed, try remaining workers
    for (uint32_t steal_attempt = 0; steal_attempt < workgroup.thread_count_; ++steal_attempt)
    {
      uint32_t target_worker_offset = (start_steal_offset + steal_attempt) % workgroup.thread_count_;

      // Skip if already checked or is self
      if (target_worker_offset == worker_offset || (steal_attempt <= workgroup.thread_count_ / 2))
      {
        continue;
      }

      if (workgroup.pop_item_from_worker(target_worker_offset, work)) [[unlikely]]
      {
        detail::adaptive_work_stealer::record_success();
        return workgroup_id{group_idx};
      }
    }
  }

  detail::adaptive_work_stealer::record_failure();

  // Apply adaptive backoff if work stealing is failing frequently
  if (detail::adaptive_work_stealer::should_yield())
  {
    std::this_thread::yield();
  }
  else
  {
    uint32_t delay = detail::adaptive_work_stealer::get_adaptive_delay();
    for (uint32_t i = 0; i < delay; ++i)
    {
      ouly::detail::pause_exec();
    }
  }

  return workgroup_id{}; // No work found
}

// NOLINTNEXTLINE
void scheduler::wake_up(worker_id thread) noexcept
{
  // Pairs with the fence in run_worker(): the producer publishes work, fences, then
  // reads status_; the worker writes status_ = false, fences, then re-scans for work.
  // At least one side must observe the other, so a sleeping worker is always woken.
  std::atomic_thread_fence(std::memory_order_seq_cst);
  auto& wake = ouly::detail::vector_access(wake_data_, thread.get_index()).get();
  // An awake worker needs no token; reading true here is ordered by the same fence pair, so the
  // worker's re-scan sees the work. Skips the read-modify-write on the common, busy path.
  if (wake.status_.load(std::memory_order_relaxed))
  {
    return;
  }
  if (!wake.status_.exchange(true, std::memory_order_acq_rel))
  {
    if constexpr (stats_compiled)
    {
      add(ouly::detail::vector_access(stats_, thread.get_index()).wake_tokens_, 1);
    }
    wake.event_.release();
  }
}

void scheduler::notify(worker_id thread) noexcept
{
  wake_up(thread);
}

auto scheduler::announce_park(worker_id thread) noexcept -> bool
{
  auto& wake = ouly::detail::vector_access(wake_data_, thread.get_index()).get();

  // Announce intent to sleep, then re-scan once: a producer that pushed work before
  // observing status_ == false will not release a token, so the re-scan is what
  // prevents a lost wakeup. The seq_cst fence orders status_ against the queue reads
  // (Dekker-style pairing with the fence in wake_up()).
  wake.status_.store(false, std::memory_order_relaxed);
  std::atomic_thread_fence(std::memory_order_seq_cst);

  if (work(thread))
  {
    wake.status_.store(true, std::memory_order_relaxed);
    return false;
  }
  return true;
}

void scheduler::cancel_park(worker_id thread) noexcept
{
  ouly::detail::vector_access(wake_data_, thread.get_index()).get().status_.store(true, std::memory_order_relaxed);
}

void scheduler::park(worker_id thread) noexcept
{
  auto& wake = ouly::detail::vector_access(wake_data_, thread.get_index()).get();
  if constexpr (stats_compiled)
  {
    auto const start = now_ns();
    wake.event_.acquire();
    auto& stats = ouly::detail::vector_access(stats_, thread.get_index());
    add(stats.park_ns_, now_ns() - start);
    add(stats.parks_, 1);
  }
  else
  {
    wake.event_.acquire();
  }
  wake.status_.store(true, std::memory_order_relaxed);
}

auto scheduler::stats_enabled() noexcept -> bool
{
  return stats_compiled;
}

auto scheduler::get_stats(worker_id thread) const noexcept -> scheduler_stats
{
  if (!stats_ || thread.get_index() >= worker_count_)
  {
    return {};
  }
  auto const& stats = ouly::detail::vector_access(stats_, thread.get_index());
  return {
   .tasks_executed = stats.tasks_executed_.load(std::memory_order_relaxed),
   .task_ns        = stats.task_ns_.load(std::memory_order_relaxed),
   .failed_scans   = stats.failed_scans_.load(std::memory_order_relaxed),
   .failed_scan_ns = stats.failed_scan_ns_.load(std::memory_order_relaxed),
   .parks          = stats.parks_.load(std::memory_order_relaxed),
   .park_ns        = stats.park_ns_.load(std::memory_order_relaxed),
   .empty_wakes    = stats.empty_wakes_.load(std::memory_order_relaxed),
   .wake_tokens    = stats.wake_tokens_.load(std::memory_order_relaxed),
  };
}

void scheduler::reset_stats() noexcept
{
  if (!stats_)
  {
    return;
  }
  for (uint32_t index = 0; index < worker_count_; ++index)
  {
    auto& stats = ouly::detail::vector_access(stats_, index);
    for (auto* counter : {&stats.tasks_executed_, &stats.task_ns_, &stats.failed_scans_, &stats.failed_scan_ns_,
                          &stats.parks_, &stats.park_ns_, &stats.empty_wakes_, &stats.wake_tokens_})
    {
      counter->store(0, std::memory_order_relaxed);
    }
  }
}

void scheduler::assign_priority_order()
{
  auto wgroup_count = static_cast<uint32_t>(workgroups_.size());

  for (uint32_t group = 0; group < wgroup_count; ++group)
  {
    auto const& g = ouly::detail::vector_access(workgroups_, group);

    for (uint32_t i = g.start_thread_idx_, end = g.thread_count_ + i; i < end; ++i)
    {
      auto& range = ouly::detail::vector_access(group_ranges_, i);
      range.mask_ |= 1U << group;
      ouly::detail::vector_access(range.priority_order_, range.count_++) = static_cast<uint8_t>(group);
    }
  }
}

auto scheduler::compute_group_range(uint32_t worker_index) -> bool
{
  auto& worker = ouly::detail::vector_access(workers_, worker_index).get();
  worker.id_   = worker_id(worker_index);
  auto& range  = ouly::detail::vector_access(group_ranges_, worker_index);

  std::sort(range.priority_order_.data(), range.priority_order_.data() + range.count_,
            [&](uint8_t first, uint8_t second) -> bool
            {
              return ouly::detail::vector_access(workgroups_, first).priority_ ==
                       ouly::detail::vector_access(workgroups_, second).priority_
                      ? first < second
                      : ouly::detail::vector_access(workgroups_, first).priority_ >
                         ouly::detail::vector_access(workgroups_, second).priority_;
            });

  // No need for complex steal range calculation with new design
  return true;
}

void scheduler::begin_execution(scheduler_worker_entry&& entry, void* user_context)
{
  workers_      = ouly::detail::owned_array<aligned_worker>(worker_count_);
  group_ranges_ = ouly::detail::owned_array<ouly::detail::v1::group_range>(worker_count_);
  wake_data_    = ouly::detail::owned_array<aligned_wake_data>(worker_count_);
  if constexpr (stats_compiled)
  {
    stats_ = ouly::detail::owned_array<ouly::detail::v1::worker_stats>(worker_count_);
  }
  // per-worker backoff is stored in each worker structure; no global init required

  threads_.reserve(worker_count_ - 1);

  assign_priority_order();

  for (uint32_t worker_index = 0; worker_index < worker_count_; ++worker_index)
  {
    auto& worker = ouly::detail::vector_access(workers_, worker_index).get();
    worker.id_   = worker_id(worker_index);

    compute_group_range(worker_index);

    auto wgroup_count = static_cast<uint32_t>(workgroups_.size());
    worker.contexts_  = ouly::detail::owned_array<task_context>(wgroup_count);
    for (uint32_t g = 0; g < wgroup_count; ++g)
    {
      ouly::detail::vector_access(worker.contexts_, g) =
       task_context(*this, user_context, worker_id(worker_index), workgroup_id(g),
                    ouly::detail::vector_access(group_ranges_, worker_index).mask_,
                    worker_index - ouly::detail::vector_access(workgroups_, g).start_thread_idx_);
    }
    ouly::detail::vector_access(wake_data_, worker_index).get().status_.store(true, std::memory_order_relaxed);
  }

  stop_ = false;
  finished_.store(0, std::memory_order_relaxed);
  auto start_counter = std::make_shared<std::latch>(worker_count_);

  entry_fn_ = [cust_entry = std::move(entry), start_counter](ouly::worker_id worker) -> void
  {
    if (cust_entry)
    {
      cust_entry(worker);
    }
    start_counter->count_down();
  };

  for (uint32_t thread = 1; thread < worker_count_; ++thread)
  {
    threads_.emplace_back(&scheduler::run_worker, this, worker_id(thread), entry_fn_);
  }

  auto& main_worker            = ouly::detail::vector_access(workers_, 0).get();
  g_worker                     = &main_worker;
  g_worker_id                  = worker_id(0);
  main_worker.current_context_ = &ouly::detail::vector_access(main_worker.contexts_, 0);

  entry_fn_(worker_id(0));

  start_counter->wait();
  entry_fn_ = {};
}

// NOLINTNEXTLINE
void scheduler::take_ownership() noexcept
{
  g_worker    = &ouly::detail::vector_access(workers_, 0).get();
  g_worker_id = worker_id(0);
}

// NOLINTNEXTLINE
void scheduler::finish_pending_tasks()
{
  wait_for_tasks();

  // First: Signal stop to prevent new task submissions
  stop_.store(true, std::memory_order_seq_cst);

  auto thread_count = static_cast<uint32_t>(worker_count_ - 1);
  while (finished_.load(std::memory_order_acquire) < thread_count)
  {
    for (uint32_t i = 1; i < worker_count_; ++i)
    {
      wake_up(worker_id(i));
    }
  }
}

void scheduler::end_execution()
{
  if (!workers_)
  {
    // begin_execution() was never called; nothing to wind down.
    stop_.store(true, std::memory_order_relaxed);
    return;
  }

  finish_pending_tasks();
  for (auto& thread : threads_)
  {
    if (thread.joinable())
    {
      thread.join();
    }
  }
  threads_.clear();
}

void scheduler::submit_internal([[maybe_unused]] worker_id src, workgroup_id dst,
                                ouly::detail::v1::work_item const& work)
{
  auto& wg = ouly::detail::vector_access(workgroups_, dst.get_index());

  // Load balancing: Try to distribute work among threads in the workgroup
  // Use round-robin assignment to balance load
  uint32_t start_offset = update_seed();

  // First, try to find an idle thread in the workgroup and push directly to its queue
  for (uint32_t attempt = 0; attempt < wg.thread_count_; ++attempt)
  {
    uint32_t worker_offset = (start_offset + attempt) % wg.thread_count_;
    uint32_t worker_index  = wg.start_thread_idx_ + worker_offset;

    auto& worker_wake_data = ouly::detail::vector_access(wake_data_, worker_index).get();

    // If worker is sleeping, try to assign work directly to its workgroup queue
    if (!worker_wake_data.status_.load(std::memory_order_acquire))
    {
      if (wg.push_item_to_worker(worker_offset, work))
      {
        wake_up(worker_id(worker_index));
        return;
      }
    }
  }

  // Try to push to any worker's queue in the workgroup with exponential backoff
  uint32_t           retry_count        = 0;
  constexpr uint32_t max_backoff_shift  = 10U;   // Maximum bit shift for backoff
  constexpr uint32_t max_backoff_cycles = 1024U; // Maximum backoff cycles

  while (true)
  {
    for (uint32_t attempt = 0; attempt < wg.thread_count_; ++attempt)
    {
      uint32_t worker_offset = (start_offset + attempt) % wg.thread_count_;
      uint32_t worker_index  = wg.start_thread_idx_ + worker_offset;

      if (wg.push_item_to_worker(worker_offset, work))
      {
        wake_up(worker_id(worker_index));
        return;
      }

      if (worker_index == src.get_index())
      {
        busy_work(src);
      }
      // Only wake workers every few failed attempts to reduce overhead
      else if (attempt % 2 == 0)
      {
        wake_up(worker_id(worker_index));
      }
    }

    // Exponential backoff to reduce contention
    uint32_t backoff_cycles = std::min(1U << std::min(retry_count, max_backoff_shift), max_backoff_cycles);
    for (uint32_t i = 0; i < backoff_cycles; ++i)
    {
      ouly::detail::pause_exec();
    }
    retry_count++;
  }
}

void scheduler::create_group(workgroup_id group, uint32_t thread_offset, uint32_t thread_count, uint32_t priority)
{
  if (group.get_index() >= workgroups_.size())
  {
    workgroups_.resize(group.get_index() + 1);
  }
  // thread_count = ouly::next_pow2(thread_count);
  worker_count_ = std::max(
   ouly::detail::vector_access(workgroups_, group.get_index()).create_group(thread_offset, thread_count, priority),
   worker_count_);
}

auto scheduler::create_group(uint32_t thread_offset, uint32_t thread_count, uint32_t priority) -> workgroup_id
{
  workgroups_.emplace_back();
  // thread_count = ouly::next_pow2(thread_count);
  worker_count_ = std::max(workgroups_.back().create_group(thread_offset, thread_count, priority), worker_count_);
  // no empty group found
  return workgroup_id(static_cast<uint32_t>(workgroups_.size() - 1));
}

void scheduler::clear_group(workgroup_id group)
{
  auto& wg = ouly::detail::vector_access(workgroups_, group.get_index());

  // Safely clear the workgroup by ensuring all operations are complete
  wg.start_thread_idx_ = 0;
  wg.thread_count_     = 0;
}

auto scheduler::has_work() const -> bool
{
  return std::ranges::any_of(workgroups_,
                             [](const auto& group) -> bool
                             {
                               return group.has_work_strong();
                             });
}

void scheduler::wait_for_tasks()
{
  while (has_work())
  {
    for (uint32_t i = 1; i < worker_count_; ++i)
    {
      wake_up(worker_id(i));
    }

    busy_work(worker_id(0));
    // The tally is only decremented after a task finishes, so during a long-running
    // task there may be nothing to help with; yield instead of burning this core.
    std::this_thread::yield();
  }
}

} // namespace ouly::v1

void ouly::v1::task_context::cooperative_wait(std::binary_semaphore& event) const
{
  using namespace std::chrono_literals;
  constexpr uint32_t spin_limit   = 64;
  constexpr auto     wait_timeout = 100us;

  uint32_t idle_spins = 0;
  while (!event.try_acquire())
  {
    // Help execute queued work while waiting.
    if (owner_->busy_work(index_))
    {
      idle_spins = 0;
      continue;
    }

    if (++idle_spins < spin_limit)
    {
      ouly::detail::pause_exec();
      continue;
    }

    // No work and the event is not signaled: block with a short timeout instead of
    // spinning, so a waiting thread does not pin a core.
    if (event.try_acquire_for(wait_timeout))
    {
      return;
    }
  }
}
