// SPDX-License-Identifier: MIT

#include "ouly/allocators/detail/memory_stats.hpp"
#include <cstdint>
#include <sstream>
#include <string>
#include <string_view>

namespace ouly::detail
{

auto print_statistics(statistics_report const& report, std::string_view tag_name, std::string_view base_statistics)
 -> std::string
{
  constexpr uint32_t max_size = 79;
  std::string        line(max_size, '=');
  line += '\n';
  std::stringstream ss;
  ss << line;
  ss << "Stats for: " << tag_name << "\n";
  ss << line;
  ss << "Arenas allocated: " << report.arenas_allocated_ << "\n"
     << "Peak allocation: " << report.peak_allocation_ << "\n"
     << "Final allocation: " << report.allocation_ << "\n"
     << "Total allocation call: " << report.allocation_count_ << "\n"
     << "Total deallocation call: " << report.deallocation_count_ << "\n"
     << "Total allocation time: " << report.allocation_time_ << " us \n"
     << "Total deallocation time: " << report.deallocation_time_ << " us\n";
  if (report.allocation_count_ > 0)
  {
    ss << "Avg allocation time: " << report.allocation_time_ / report.allocation_count_ << " us\n";
  }
  if (report.deallocation_count_ > 0)
  {
    ss << "Avg deallocation time: " << report.deallocation_time_ / report.deallocation_count_ << " us\n";
  }
  ss << line;
  if (!base_statistics.empty())
  {
    ss << base_statistics;
    ss << line;
  }
  return ss.str();
}

} // namespace ouly::detail
