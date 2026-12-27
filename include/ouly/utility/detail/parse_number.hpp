// SPDX-License-Identifier: MIT
#pragma once

#include "ouly/utility/user_config.hpp"
#include <charconv>
#include <concepts>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <type_traits>

/**
 * The part of ouly/utility/from_chars.hpp that does not need fast_float, for headers that are included widely.
 */
namespace ouly
{

template <std::integral T>
void from_chars(std::string_view sv, T& value)
{
  using namespace std::string_view_literals;

  constexpr int default_base = 10;
  constexpr int base_16      = 16;
  constexpr int base_8       = 8;

  int base = default_base;
  if (sv.starts_with("0x"sv))
  {
    base = base_16;
    sv.remove_prefix(2);
  }
  else if (sv.starts_with("0"sv) && sv.size() > 1)
  {
    base = base_8;
    sv.remove_prefix(1);
  }

  const char* begin = sv.data();
  const char* end   = begin + sv.size();

  // std::from_chars does not take the wide character types
  using parsed_type  = std::conditional_t<std::is_signed_v<T>, std::make_signed<T>, std::make_unsigned<T>>::type;
  parsed_type parsed = {};
  auto        result = std::from_chars(begin, end, parsed, base);
  if (result.ec != std::errc{} || result.ptr != end)
  {
    throw std::runtime_error("std::from_chars conversion error");
  }
  value = static_cast<T>(parsed);
}

} // namespace ouly

namespace ouly::detail
{

/**
 * @brief Parses the spellings of nan and infinity
 * @return false when the text is neither; @p value is then unchanged
 */
template <std::floating_point T>
auto parse_non_finite(std::string_view sv, T& value) noexcept -> bool
{
  using namespace std::string_view_literals;

  if (sv == ".nan"sv || sv == "nan"sv)
  {
    value = std::numeric_limits<T>::quiet_NaN();
    return true;
  }
  if (sv == ".inf"sv || sv == "inf"sv)
  {
    value = std::numeric_limits<T>::infinity();
    return true;
  }
  if (sv == "-.inf"sv || sv == "-inf"sv)
  {
    value = -std::numeric_limits<T>::infinity();
    return true;
  }
  return false;
}

} // namespace ouly::detail
