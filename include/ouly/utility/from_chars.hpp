// SPDX-License-Identifier: MIT
#pragma once

#include "ouly/utility/detail/parse_number.hpp"
#include "ouly/utility/user_config.hpp"
#include <charconv>
#include <concepts>
#include <stdexcept>
#include <string_view>
#include <system_error>

#if __has_include(<fast_float/fast_float.h>)
#include <fast_float/fast_float.h>
namespace ouly::detail
{
constexpr bool has_fast_float = true;
}
#else
namespace ouly::detail
{
constexpr bool has_fast_float = false;
}
namespace fast_float
{
template <typename T>
void from_chars(const char* first, const char* last, T& value, int base = 0);
}
#endif

namespace ouly
{

template <std::floating_point T>
void from_chars(std::string_view sv, T& value)
{
  if (!detail::parse_non_finite(sv, value))
  {
    const char* begin = sv.data();
    const char* end   = begin + sv.size();

    if constexpr (ouly::detail::has_fast_float)
    {
      // Use fast_float for floating point types if available.
      auto result = fast_float::from_chars(begin, end, value);
      if (result.ec != std::errc{} || result.ptr != end)
      {
        throw std::runtime_error("fast_float conversion error");
      }
    }
    else
    {
      auto result = std::from_chars(begin, end, value);
      if (result.ec != std::errc{} || result.ptr != end)
      {
        throw std::runtime_error("std::from_chars conversion error");
      }
    }
  }
}

} // namespace ouly
