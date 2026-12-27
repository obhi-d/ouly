// SPDX-License-Identifier: MIT

#include "ouly/utility/convert.hpp"
#include <memory>
#include <string_view>

namespace ouly
{

auto convert<std::unique_ptr<char[]>>::to_type(std::unique_ptr<char[]> const& ref) -> std::string_view
{
  return ref ? std::string_view{ref.get()} : std::string_view{};
}

auto convert<std::unique_ptr<char[]>>::from_type(std::unique_ptr<char[]>& ref, std::string_view v) -> void
{
  // to_type() reads the buffer back as a C string, so it must be terminated
  ref = std::make_unique<char[]>(v.size() + 1);
  v.copy(ref.get(), v.size());
  ref[v.size()] = '\0';
}

} // namespace ouly
