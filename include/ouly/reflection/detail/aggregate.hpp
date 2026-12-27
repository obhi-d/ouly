// SPDX-License-Identifier: MIT
#pragma once

#include "ouly/utility/always_false.hpp"
#include <cstddef>
#include <type_traits>
#include <utility>

namespace ouly::detail
{

struct anyinit
{
  template <typename T>
  operator T() const noexcept;
};

inline constexpr std::size_t max_aggregate_fields = 64;

template <typename T, typename... Init>
concept BraceInitializableFrom = requires { T{Init()...}; };

template <typename T, typename... Init>
consteval auto count_aggregate_fields() noexcept -> std::size_t
{
  // Iterate forward so that compiler finds the match quickly
  if constexpr (sizeof...(Init) > max_aggregate_fields || !BraceInitializableFrom<T, Init..., anyinit>)
  {
    return sizeof...(Init);
  }
  else
  {
    return count_aggregate_fields<T, Init..., anyinit>();
  }
}

/**
 * @brief Number of initializers an aggregate accepts, evaluated once per type because every aggregate_lookup needs it.
 * Types with more than max_aggregate_fields fields report max_aggregate_fields + 1.
 */
template <typename T>
inline constexpr std::size_t aggregate_field_count = count_aggregate_fields<T>();

template <typename T>
extern T const xobj{};

template <class T, class Fn>
// NOLINTNEXTLINE
[[nodiscard]] constexpr auto aggregate_lookup(Fn&& fn, T&& obj) noexcept -> decltype(auto);

template <class T, class Fn>
// NOLINTNEXTLINE
[[nodiscard]] constexpr auto aggregate_lookup(Fn&& fn) noexcept -> decltype(auto)
{
  return aggregate_lookup(static_cast<Fn&&>(fn), xobj<std::remove_cvref_t<T>>);
}

} // namespace ouly::detail

// Compilers take structured binding packs as an extension before C++26; GCC does not announce that.
#if (defined(__cpp_structured_bindings) && __cpp_structured_bindings >= 202411L) ||                                    \
 (defined(__GNUC__) && !defined(__clang__) && __GNUC__ >= 16)

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wc++26-extensions"

namespace ouly::detail
{

template <class T, class Fn>
// NOLINTNEXTLINE
[[nodiscard]] constexpr auto aggregate_lookup(Fn&& fn, T&& obj) noexcept -> decltype(auto)
{
  constexpr std::size_t count = aggregate_field_count<std::remove_cvref_t<T>>;
  static_assert(count <= max_aggregate_fields,
                "This type has more than 64 members, for streaming, split it up into multiple classes.");
  if constexpr (count == 0)
  {
    return static_cast<Fn&&>(fn)();
  }
  else
  {
    auto&& [... args] = static_cast<T&&>(obj);
    static_assert(sizeof...(args) == count, "Raw array members are not supported.");
    return static_cast<Fn&&>(fn)(static_cast<decltype(args)&&>(args)...);
  }
}

} // namespace ouly::detail

#pragma GCC diagnostic pop

#else
#include "ouly/reflection/detail/aggregate_lookup_by_count.hpp"
#endif
