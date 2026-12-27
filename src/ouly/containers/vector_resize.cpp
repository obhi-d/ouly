// SPDX-License-Identifier: MIT

#include "ouly/containers/detail/vector_resize.hpp"
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ouly::detail
{

void resize_filled(std::vector<void*>& items, std::size_t size)
{
  items.resize(size, nullptr);
}

void resize_filled(std::vector<std::uint64_t>& items, std::size_t size)
{
  items.resize(size, 0);
}

void release_excess(std::vector<void*>& items) noexcept
{
  items.shrink_to_fit();
}

void release_excess(std::vector<std::uint64_t>& items) noexcept
{
  items.shrink_to_fit();
}

} // namespace ouly::detail
