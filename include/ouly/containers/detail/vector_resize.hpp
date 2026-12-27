// SPDX-License-Identifier: MIT
#pragma once

#include "ouly/utility/common.hpp"
#include <cstddef>
#include <cstdint>
#include <vector>

/**
 * Compiled resizing for the vectors that container templates keep whatever their type arguments are. Compilers that
 * instantiate constexpr functions early would otherwise pay for it in every file that includes such a container.
 */
namespace ouly::detail
{

OULY_API void resize_filled(std::vector<void*>& items, std::size_t size);
OULY_API void resize_filled(std::vector<std::uint64_t>& items, std::size_t size);
OULY_API void release_excess(std::vector<void*>& items) noexcept;
OULY_API void release_excess(std::vector<std::uint64_t>& items) noexcept;

} // namespace ouly::detail
