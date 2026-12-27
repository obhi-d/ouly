// SPDX-License-Identifier: MIT
#pragma once

/**
 * @file otn_types.hpp
 * @brief How C++ types map to OTN values, shared by the reflected reader and writer.
 */

#include "ouly/dsl/otn.hpp"
#include "ouly/reflection/detail/visitor_helpers.hpp"
#include "ouly/reflection/visitor_impl.hpp"
#include "ouly/serializers/config.hpp"
#include "ouly/utility/convert.hpp"
#include "ouly/utility/detail/concepts.hpp"
#include "ouly/utility/runtime_type.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace ouly::otn
{

/**
 * @brief Opts a type into positional output, under this name
 *
 * The writer then declares `struct <name> { ... }` with the fields of the type and gives their values without names.
 *
 * ```cpp
 * template <>
 * inline constexpr std::string_view ouly::otn::struct_name<node> = "Node";
 * ```
 */
template <typename T>
inline constexpr std::string_view struct_name = {};

} // namespace ouly::otn

namespace ouly::detail
{

enum class otn_kind : std::uint8_t
{
  structure,
  runtime_type,
  custom,
  text,
  converted,
  tuple,
  map,
  array,
  variant,
  boolean,
  number,
  enumeration,
  pointer,
  optional,
  monostate,
  unsupported,
};

/** Converts to and from a string */
template <typename T>
concept OtnText =
 Convertible<T> && std::is_convertible_v<convertible_to_type<T>, std::string_view> &&
 (ConvertibleFrom<T, std::string_view> || std::is_constructible_v<convertible_to_type<T>, std::string_view>);

/** Read by `in >> value` or written by `out << value`, which handle exactly one value */
template <typename T>
concept OtnCustom = InputSerializableClass<T, ouly::otn::reader> || OutputSerializableClass<T, ouly::otn::writer>;

/** Same order as ouly::visit */
// NOLINTBEGIN(bugprone-branch-clone)
template <typename T>
consteval auto otn_kind_of() -> otn_kind
{
  if constexpr (ExplicitlyReflected<T>)
  {
    return otn_kind::structure;
  }
  else if constexpr (RuntimeTypeLike<T>)
  {
    return otn_kind::runtime_type;
  }
  else if constexpr (AnyLike<T>)
  {
    return otn_kind::unsupported;
  }
  else if constexpr (OtnCustom<T>)
  {
    return otn_kind::custom;
  }
  else if constexpr (OtnText<T>)
  {
    return otn_kind::text;
  }
  else if constexpr (Convertible<T>)
  {
    return otn_kind::converted;
  }
  else if constexpr (TupleLike<T>)
  {
    return otn_kind::tuple;
  }
  else if constexpr (SoaVectorLike<T>)
  {
    return otn_kind::array;
  }
  else if constexpr (ContainerLike<T>)
  {
    return MapLike<T> ? otn_kind::map : otn_kind::array;
  }
  else if constexpr (VariantLike<T>)
  {
    return otn_kind::variant;
  }
  else if constexpr (BoolLike<T>)
  {
    return otn_kind::boolean;
  }
  else if constexpr (IntegerLike<T> || FloatLike<T>)
  {
    return otn_kind::number;
  }
  else if constexpr (EnumLike<T>)
  {
    return otn_kind::enumeration;
  }
  else if constexpr (PointerLike<T>)
  {
    return otn_kind::pointer;
  }
  else if constexpr (OptionalLike<T>)
  {
    return otn_kind::optional;
  }
  else if constexpr (MonostateLike<T>)
  {
    return otn_kind::monostate;
  }
  else if constexpr (Aggregate<T>)
  {
    return otn_kind::structure;
  }
  else
  {
    return otn_kind::unsupported;
  }
}
// NOLINTEND(bugprone-branch-clone)

/** A map whose keys are strings is an object, any other one an array of [key, value] */
template <typename T>
consteval auto otn_is_object_map() -> bool
{
  if constexpr (otn_kind_of<T>() == otn_kind::map)
  {
    return otn_kind_of<std::decay_t<typename T::key_type>>() == otn_kind::text;
  }
  else
  {
    return false;
  }
}

template <typename T>
inline constexpr bool otn_is_root = otn_kind_of<T>() == otn_kind::structure || otn_is_object_map<T>();

template <typename Config, typename T>
inline constexpr bool otn_mutates = requires { typename Config::mutate_enums_type; } && std::is_enum_v<T>;

inline constexpr std::size_t otn_max_fields = 256;

struct otn_field_table
{
  std::span<std::string_view const> names_;
  void (*read_)(ouly::otn::reader& in, void* object, std::uint32_t index) = nullptr;
};

template <typename Config, typename T>
auto otn_field_names() -> std::span<std::string_view const>
{
  using transform_type = transform_t<Config>;
  if constexpr (ExplicitlyReflected<T>)
  {
    static_assert(field_count<T> <= otn_max_fields, "This type has too many fields, split it up");
    static auto const names = []<std::size_t... I>(std::index_sequence<I...>) -> auto
    {
      return std::array<std::string_view, sizeof...(I)>{
       decltype(field_at<T, I>())::template cache_key<transform_type>()...};
    }(std::make_index_sequence<field_count<T>>());
    return names;
  }
  else
  {
    static auto const names = []<std::size_t... I>(std::index_sequence<I...>) -> auto
    {
      [[maybe_unused]] auto const& strings = get_cached_field_names<T, transform_type>();
      return std::array<std::string_view, sizeof...(I)>{std::string_view(strings[I])...};
    }(std::make_index_sequence<aggregate_field_count<T>>());
    return names;
  }
}

/** The only field of a tagged object that holds a value which is not a struct */
template <typename Config>
auto otn_value_field_names() -> std::span<std::string_view const>
{
  static std::array<std::string_view, 1> const names{cache_key<transform_t<Config>, "value">()};
  return names;
}

/** @return The name if it can be a tag, otherwise the struct name of the type if it has one, otherwise `_<index>` */
[[nodiscard]] OULY_API auto otn_alternative_tag(std::string_view name, std::string_view struct_name, std::size_t index)
 -> std::string;

template <typename T>
auto otn_variant_tags() -> std::span<std::string const>
{
  static auto const tags = []<std::size_t... I>(std::index_sequence<I...>) -> auto
  {
    return std::array<std::string, sizeof...(I)>{otn_alternative_tag(
     ouly::index_transform<T>::from_index(I), ouly::otn::struct_name<std::variant_alternative_t<I, T>>, I)...};
  }(std::make_index_sequence<std::variant_size_v<T>>());
  return tags;
}

template <typename T>
inline constexpr std::size_t otn_monostate_index = std::variant_npos;

template <typename... T>
inline constexpr std::size_t otn_monostate_index<std::variant<T...>> = []() -> std::size_t
{
  std::size_t index = 0;
  bool const  found = ((std::same_as<T, std::monostate> || (++index, false)) || ...);
  return found ? index : std::variant_npos;
}();

/**
 * @brief The names of the types a runtime_type may hold
 */
class otn_type_table
{
public:
  using read_fn  = void (*)(ouly::otn::reader& in, ouly::any& storage);
  using write_fn = bool (*)(ouly::otn::writer& out, ouly::any const& storage, std::string_view tag);

  struct entry
  {
    std::string   name_;
    ouly::type_id id_;
    std::uint32_t type_hash_ = 0;
    read_fn       read_      = nullptr;
    write_fn      write_     = nullptr;
  };

  OULY_API void add(entry added);

  [[nodiscard]] OULY_API auto find(std::string_view name) const noexcept -> entry const*;
  [[nodiscard]] OULY_API auto find(ouly::type_id id) const noexcept -> entry const*;

private:
  std::vector<entry> entries_;
};

} // namespace ouly::detail
