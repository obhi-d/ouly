// SPDX-License-Identifier: MIT
#pragma once

#include "ouly/reflection/detail/field_helpers.hpp"
#include "ouly/serializers/detail/otn_types.hpp"
#include <algorithm>
#include <concepts>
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
 * @brief Writes an object as one value, behind writer::key() or as an item of an array
 */
template <typename Config = ouly::config<>, typename T>
void write_value(writer& out, T const& obj);

} // namespace ouly::otn

namespace ouly::detail
{

using otn_write_field_fn = void (*)(ouly::otn::writer& out, void const* object, std::uint32_t index);

/** Writes all fields with their names, without the braces of an object */
OULY_API void otn_write_named_fields(ouly::otn::writer& out, std::span<std::string_view const> names,
                                     otn_write_field_fn write, void const* object);

/** Writes an object; by position when asked to and as far as the fields can be declared */
OULY_API void otn_write_object(ouly::otn::writer& out, std::string_view tag, bool by_position,
                               std::span<std::string_view const> names, otn_write_field_fn write, void const* object);

OULY_API void otn_write_runtime_type(ouly::otn::writer& out, ouly::type_id id, ouly::any const& value);

template <typename Config, typename T, typename Fn>
void otn_with_text(T const& obj, Fn const& fn)
{
  if constexpr (otn_mutates<Config, T>)
  {
    fn(std::string_view(transform_t<Config>::transform(ouly::convert<T>::to_type(obj))));
  }
  else
  {
    fn(std::string_view(ouly::convert<T>::to_type(obj)));
  }
}

template <typename Config, typename T>
void otn_write_field([[maybe_unused]] ouly::otn::writer& out, void const* object, [[maybe_unused]] std::uint32_t index)
{
  [[maybe_unused]] auto const& obj = *static_cast<T const*>(object);
  if constexpr (ExplicitlyReflected<T>)
  {
    for_each_field(
     [&]<typename Decl, std::size_t I>(T const& source, Decl const& decl,
                                       std::integral_constant<std::size_t, I> /*unused*/) -> void
     {
       if (I == index)
       {
         ouly::otn::write_value<Config>(out, decl.value(source));
       }
     },
     obj);
  }
  else if constexpr (aggregate_field_count<T> > 0)
  {
    auto const slots = get_field_slots(obj);
    [&]<std::size_t... I>(std::index_sequence<I...>) -> void
    {
      ((I == index ? ouly::otn::write_value<Config>(out, field_slot_at<I>(slots).member_) : void()), ...);
    }(std::make_index_sequence<aggregate_field_count<T>>());
  }
}

template <typename Config, typename T>
void otn_write_value_field(ouly::otn::writer& out, void const* object, std::uint32_t /*index*/)
{
  ouly::otn::write_value<Config>(out, *static_cast<T const*>(object));
}

/** Writes a tagged object: the fields of a struct, or any other type as its `value` */
template <typename Config, typename T>
void otn_write_alternative(ouly::otn::writer& out, T const& obj, std::string_view tag)
{
  if constexpr (otn_kind_of<T>() == otn_kind::structure)
  {
    otn_write_object(out, tag, !ouly::otn::struct_name<T>.empty(), otn_field_names<Config, T>(),
                     &otn_write_field<Config, T>, &obj);
  }
  else
  {
    otn_write_object(out, tag, false, otn_value_field_names<Config>(), &otn_write_value_field<Config, T>, &obj);
  }
}

template <typename Config, typename T>
void otn_write_variant(ouly::otn::writer& out, T const& obj)
{
  if (obj.index() == otn_monostate_index<T>) // also when valueless
  {
    out.null();
    return;
  }
  [&]<std::size_t... I>(std::index_sequence<I...>) -> void
  {
    ((I == obj.index() ? otn_write_alternative<Config>(out, *std::get_if<I>(&obj), otn_variant_tags<T>()[I]) : void()),
     ...);
  }(std::make_index_sequence<std::variant_size_v<T>>());
}

template <typename Config, typename T>
void otn_write_tuple(ouly::otn::writer& out, T const& obj)
{
  out.begin_array();
  [&]<std::size_t... I>(std::index_sequence<I...>) -> void
  {
    (ouly::otn::write_value<Config>(out, std::get<I>(obj)), ...);
  }(std::make_index_sequence<std::tuple_size_v<T>>());
  out.end_array();
}

/** Written in the order of the keys, so equal containers give the same text whatever the order of their insertions */
template <typename T>
concept OtnHashed = requires { typename T::hasher; };

template <typename Config, typename T>
void otn_write_object_map_items(ouly::otn::writer& out, T const& obj)
{
  auto const write = [&out](std::string_view key, auto const& value) -> void
  {
    out.key(key);
    ouly::otn::write_value<Config>(out, value);
  };

  if constexpr (OtnHashed<T>)
  {
    std::vector<std::pair<std::string, typename T::mapped_type const*>> sorted;
    sorted.reserve(obj.size());
    for (auto const& entry : obj)
    {
      otn_with_text<Config>(entry.first,
                            [&](std::string_view key) -> void
                            {
                              sorted.emplace_back(key, &entry.second);
                            });
    }
    std::ranges::stable_sort(sorted,
                             [](auto const& first, auto const& second) -> bool
                             {
                               return first.first < second.first;
                             });
    for (auto const& [key, value] : sorted)
    {
      write(key, *value);
    }
  }
  else
  {
    for (auto const& entry : obj)
    {
      otn_with_text<Config>(entry.first,
                            [&](std::string_view key) -> void
                            {
                              write(key, entry.second);
                            });
    }
  }
}

template <typename Config, typename T>
void otn_write_array(ouly::otn::writer& out, T const& obj)
{
  out.begin_array();
  if constexpr (SoaVectorLike<T>)
  {
    for (auto const& value : soavector_value_view<T>(obj))
    {
      ouly::otn::write_value<Config>(out, value);
    }
  }
  else if constexpr (OtnHashed<T> && requires(typename T::key_type const& key) { key < key; })
  {
    auto const key_of = [](typename T::value_type const& value) -> typename T::key_type const&
    {
      if constexpr (MapLike<T>)
      {
        return value.first;
      }
      else
      {
        return value;
      }
    };
    std::vector<typename T::value_type const*> sorted;
    sorted.reserve(obj.size());
    for (auto const& value : obj)
    {
      sorted.push_back(&value);
    }
    std::ranges::stable_sort(sorted,
                             [&key_of](auto const* first, auto const* second) -> bool
                             {
                               return key_of(*first) < key_of(*second);
                             });
    for (auto const* value : sorted)
    {
      ouly::otn::write_value<Config>(out, *value);
    }
  }
  else if constexpr (HasValueType<T>)
  {
    // Names the type because std::vector<bool> iterates over proxies
    for (typename T::value_type const& value : obj)
    {
      ouly::otn::write_value<Config>(out, value);
    }
  }
  else
  {
    for (auto const& value : obj)
    {
      ouly::otn::write_value<Config>(out, value);
    }
  }
  out.end_array();
}

} // namespace ouly::detail

namespace ouly::otn
{

template <typename Config, typename T>
void write_value(writer& out, T const& obj)
{
  using ouly::detail::otn_kind;
  constexpr auto kind = ouly::detail::otn_kind_of<T>();

  static_assert(kind != otn_kind::unsupported, "This type is not serializable");
  if constexpr (kind == otn_kind::structure)
  {
    ouly::detail::otn_write_alternative<Config>(out, obj, struct_name<T>);
  }
  else if constexpr (kind == otn_kind::runtime_type)
  {
    ouly::detail::otn_write_runtime_type(out, obj.id_, obj.value_);
  }
  else if constexpr (kind == otn_kind::custom)
  {
    out << obj;
  }
  else if constexpr (kind == otn_kind::text)
  {
    ouly::detail::otn_with_text<Config>(obj,
                                        [&out](std::string_view text) -> void
                                        {
                                          if constexpr (std::is_enum_v<T>)
                                          {
                                            out.word(text);
                                          }
                                          else
                                          {
                                            out.string(text);
                                          }
                                        });
  }
  else if constexpr (kind == otn_kind::converted)
  {
    ouly::detail::convertible_to_type<T> const value = ouly::convert<T>::to_type(obj);
    write_value<Config>(out, value);
  }
  else if constexpr (kind == otn_kind::tuple)
  {
    ouly::detail::otn_write_tuple<Config>(out, obj);
  }
  else if constexpr (ouly::detail::otn_is_object_map<T>())
  {
    out.begin_object();
    ouly::detail::otn_write_object_map_items<Config>(out, obj);
    out.end_object();
  }
  else if constexpr (kind == otn_kind::map || kind == otn_kind::array)
  {
    ouly::detail::otn_write_array<Config>(out, obj);
  }
  else if constexpr (kind == otn_kind::variant)
  {
    ouly::detail::otn_write_variant<Config>(out, obj);
  }
  else if constexpr (kind == otn_kind::boolean)
  {
    out.boolean(obj);
  }
  else if constexpr (kind == otn_kind::number)
  {
    out.number(static_cast<std::conditional_t<std::same_as<T, long double>, double, T>>(obj));
  }
  else if constexpr (kind == otn_kind::enumeration)
  {
    out.number(static_cast<std::underlying_type_t<T>>(obj));
  }
  else if constexpr (kind == otn_kind::pointer || kind == otn_kind::optional)
  {
    if (obj)
    {
      write_value<Config>(out, *obj);
    }
    else
    {
      out.null();
    }
  }
  else if constexpr (kind == otn_kind::monostate)
  {
    out.null();
  }
}

} // namespace ouly::otn
