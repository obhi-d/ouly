// SPDX-License-Identifier: MIT
#pragma once

#include "ouly/reflection/detail/field_helpers.hpp"
#include "ouly/serializers/detail/otn_types.hpp"
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>

namespace ouly::otn
{

/**
 * @brief Reads the value of the current event into an object
 *
 * Leaves the reader at the last event of the value. A struct keeps the fields the text leaves out, and a tuple or a
 * fixed array the elements; everything else is replaced.
 */
template <typename Config = ouly::config<>, typename T>
void read_value(reader& in, T& obj);

} // namespace ouly::otn

namespace ouly::detail
{

using otn_read_root_fn = void (*)(ouly::otn::reader& in, void* object);

/** Runs the function on a new reader; what it throws leaves as an otn::error */
OULY_API void otn_read_document(ouly::otn::reader& in, otn_read_root_fn read, void* object);

/** @return The index of the alternative the current event names; @p null_index, unless npos, stands for null */
[[nodiscard]] OULY_API auto otn_read_variant_index(ouly::otn::reader& in, std::span<std::string const> tags,
                                                   std::size_t null_index) -> std::size_t;

/** @return The bound type the current event names, or nullptr for null */
[[nodiscard]] OULY_API auto otn_read_runtime_type(ouly::otn::reader& in) -> otn_type_table::entry const*;

[[noreturn]] OULY_API void otn_fail_number(ouly::otn::reader const& in, bool is_integer);
[[noreturn]] OULY_API void otn_fail_capacity(ouly::otn::reader const& in, std::size_t capacity);

/** Fails unless the current event is a string, or a word where names are allowed */
OULY_API void otn_expect_text(ouly::otn::reader const& in, bool allow_word);

template <typename Config, typename T>
void otn_assign_text(ouly::otn::reader const& in, T& obj, std::string_view text, [[maybe_unused]] bool in_place)
{
  if constexpr (std::same_as<T, std::string_view>)
  {
    if (!in_place)
    {
      in.fail("this field refers to the text of the document, so its string cannot have escapes");
    }
  }

  auto const assign = [&obj](std::string_view value) -> void
  {
    if constexpr (ConvertibleFrom<T, std::string_view>)
    {
      ouly::convert<T>::from_type(obj, value);
    }
    else
    {
      ouly::convert<T>::from_type(obj, convertible_to_type<T>(value));
    }
  };
  if constexpr (otn_mutates<Config, T>)
  {
    assign(transform_t<Config>::transform(text));
  }
  else
  {
    assign(text);
  }
}

template <typename T>
void otn_read_number(ouly::otn::reader const& in, T& obj)
{
  auto const& value = in.current();
  if (value.type_ != ouly::otn::event_type::number || !ouly::otn::to_number(value.text_, obj))
  {
    otn_fail_number(in, std::integral<T>);
  }
}

template <typename Config, typename T, typename Decl>
void otn_read_member(ouly::otn::reader& in, T& obj, Decl const& decl)
{
  if constexpr (requires { decl.offset(obj); })
  {
    ouly::otn::read_value<Config>(in, *decl.offset(obj));
  }
  else
  {
    using member_type = typename Decl::MemTy;
    if constexpr (otn_kind_of<member_type>() == otn_kind::structure && std::copy_constructible<member_type>)
    {
      member_type value = decl.value(std::as_const(obj));
      ouly::otn::read_value<Config>(in, value);
      decl.value(obj, std::move(value));
    }
    else
    {
      member_type value{};
      ouly::otn::read_value<Config>(in, value);
      decl.value(obj, std::move(value));
    }
  }
}

template <typename Config, typename T>
void otn_read_field([[maybe_unused]] ouly::otn::reader& in, void* object, [[maybe_unused]] std::uint32_t index)
{
  [[maybe_unused]] auto& obj = *static_cast<T*>(object);
  if constexpr (ExplicitlyReflected<T>)
  {
    for_each_field(
     [&]<typename Decl, std::size_t I>(T& target, Decl const& decl,
                                       std::integral_constant<std::size_t, I> /*unused*/) -> void
     {
       if (I == index)
       {
         otn_read_member<Config>(in, target, decl);
       }
     },
     obj);
  }
  else if constexpr (aggregate_field_count<T> > 0)
  {
    auto const slots = get_field_slots(obj);
    [&]<std::size_t... I>(std::index_sequence<I...>) -> void
    {
      ((I == index ? ouly::otn::read_value<Config>(in, field_slot_at<I>(slots).member_) : void()), ...);
    }(std::make_index_sequence<aggregate_field_count<T>>());
  }
}

template <typename Config, typename T>
void otn_read_value_field(ouly::otn::reader& in, void* object, std::uint32_t /*index*/)
{
  ouly::otn::read_value<Config>(in, *static_cast<T*>(object));
}

/** Reads a tagged object: the fields of a struct, or the `value` of any other type */
template <typename Config, typename T>
void otn_read_alternative(ouly::otn::reader& in, T& obj)
{
  if constexpr (otn_kind_of<T>() == otn_kind::structure)
  {
    ouly::otn::read_value<Config>(in, obj);
  }
  else
  {
    otn_read_fields(in, {.names_ = otn_value_field_names<Config>(), .read_ = &otn_read_value_field<Config, T>}, &obj);
  }
}

template <typename Config, typename T>
void otn_read_variant(ouly::otn::reader& in, T& obj)
{
  auto const index = otn_read_variant_index(in, otn_variant_tags<T>(), otn_monostate_index<T>);
  auto const read  = [&]<std::size_t I>(std::integral_constant<std::size_t, I> /*unused*/) -> void
  {
    auto& value = obj.template emplace<I>();
    if (in.current().type_ != ouly::otn::event_type::null)
    {
      otn_read_alternative<Config>(in, value);
    }
  };
  [&]<std::size_t... I>(std::index_sequence<I...>) -> void
  {
    ((I == index ? read(std::integral_constant<std::size_t, I>()) : void()), ...);
  }(std::make_index_sequence<std::variant_size_v<T>>());
}

/** @return How many elements were given; the others keep their value */
template <typename Config, typename T>
auto otn_read_tuple(ouly::otn::reader& in, T& obj) -> std::size_t
{
  constexpr std::size_t count = std::tuple_size_v<T>;

  in.expect(ouly::otn::event_type::begin_array);
  std::size_t index = 0;
  for (; in.next_item(); ++index)
  {
    if (index == count)
    {
      otn_fail_capacity(in, count);
    }
    [&]<std::size_t... I>(std::index_sequence<I...>) -> void
    {
      ((I == index ? ouly::otn::read_value<Config>(in, std::get<I>(obj)) : void()), ...);
    }(std::make_index_sequence<count>());
  }
  return index;
}

template <typename T, typename Key, typename Value>
void otn_insert(T& obj, Key& key, Value& value, ouly::otn::position where)
{
  if constexpr (requires { static_cast<bool>(obj.emplace(std::move(key), std::move(value)).second); })
  {
    if (!obj.emplace(std::move(key), std::move(value)).second)
    {
      throw ouly::otn::error(where, "this key is given twice");
    }
  }
  else
  {
    obj.emplace(std::move(key), std::move(value));
  }
}

template <typename Config, typename T>
void otn_read_map(ouly::otn::reader& in, T& obj)
{
  using key_type    = std::decay_t<typename T::key_type>;
  using mapped_type = std::decay_t<typename T::mapped_type>;

  obj.clear();
  if constexpr (otn_is_object_map<T>())
  {
    in.expect(ouly::otn::event_type::begin_object);
    while (in.next_item())
    {
      auto const& item  = in.current();
      auto const  where = item.key_where_;
      key_type    key{};
      otn_assign_text<Config>(in, key, item.key_, item.key_in_place_);
      mapped_type value{};
      ouly::otn::read_value<Config>(in, value);
      otn_insert(obj, key, value, where);
    }
  }
  else
  {
    in.expect(ouly::otn::event_type::begin_array);
    while (in.next_item())
    {
      auto const                       where = in.current().where_;
      std::pair<key_type, mapped_type> entry{};
      if (otn_read_tuple<Config>(in, entry) != 2)
      {
        throw ouly::otn::error(where, "an entry of this map is [key, value]");
      }
      otn_insert(obj, entry.first, entry.second, where);
    }
  }
}

template <typename T>
struct otn_element
{
  using type = array_value_type<T>;
};

template <HasValueType T>
struct otn_element<T>
{
  using type = std::decay_t<typename T::value_type>;
};

template <typename Config, typename T>
void otn_read_array(ouly::otn::reader& in, T& obj)
{
  using element_type = typename otn_element<T>::type;

  in.expect(ouly::otn::event_type::begin_array);
  if constexpr (!SoaVectorLike<T> && !ContainerHasEmplaceBack<T> && ContainerHasArrayValueAssignable<T>)
  {
    // Fixed size: elements that are not given keep their value
    std::size_t const capacity = std::size(obj);
    for (std::size_t index = 0; in.next_item(); ++index)
    {
      if (index == capacity)
      {
        otn_fail_capacity(in, capacity);
      }
      ouly::otn::read_value<Config>(in, obj[index]);
    }
  }
  else
  {
    obj.clear();
    while (in.next_item())
    {
      if constexpr (requires {
                      { obj.emplace_back() } -> std::same_as<element_type&>;
                    })
      {
        ouly::otn::read_value<Config>(in, obj.emplace_back());
      }
      else
      {
        element_type element{};
        ouly::otn::read_value<Config>(in, element);
        if constexpr (SoaVectorLike<T>)
        {
          obj.push_back(std::move(element));
        }
        else if constexpr (ContainerHasEmplaceBack<T>)
        {
          obj.emplace_back(std::move(element));
        }
        else
        {
          obj.emplace(std::move(element));
        }
      }
    }
  }
}

template <typename Config, typename T>
void otn_read_pointer(ouly::otn::reader& in, T& obj)
{
  using pointee_type = pointer_class_type<T>;

  if (in.current().type_ == ouly::otn::event_type::null)
  {
    obj = nullptr;
    return;
  }

  // Always a new object: the old one may be shared
  if constexpr (std::same_as<T, std::shared_ptr<pointee_type>>)
  {
    obj = std::make_shared<pointee_type>();
  }
  else
  {
    obj = T(new pointee_type());
  }
  ouly::otn::read_value<Config>(in, *obj);
}

} // namespace ouly::detail

namespace ouly::otn
{

template <typename Config, typename T>
void read_value(reader& in, T& obj)
{
  using ouly::detail::otn_kind;
  constexpr auto kind = ouly::detail::otn_kind_of<T>();

  static_assert(kind != otn_kind::unsupported, "This type is not serializable");
  if constexpr (kind == otn_kind::structure)
  {
    ouly::detail::otn_read_fields(
     in, {.names_ = ouly::detail::otn_field_names<Config, T>(), .read_ = &ouly::detail::otn_read_field<Config, T>},
     &obj);
    post_read(obj);
  }
  else if constexpr (kind == otn_kind::runtime_type)
  {
    auto const* type = ouly::detail::otn_read_runtime_type(in);
    if (type == nullptr)
    {
      obj = {};
      return;
    }
    obj.id_ = type->id_;
    type->read_(in, obj.value_);
  }
  else if constexpr (kind == otn_kind::custom)
  {
    in >> obj;
  }
  else if constexpr (kind == otn_kind::text)
  {
    ouly::detail::otn_expect_text(in, std::is_enum_v<T>);
    ouly::detail::otn_assign_text<Config>(in, obj, in.current().text_, in.current().text_in_place_);
  }
  else if constexpr (kind == otn_kind::converted)
  {
    ouly::detail::convertible_to_type<T> value = ouly::convert<T>::to_type(std::as_const(obj));
    read_value<Config>(in, value);
    ouly::convert<T>::from_type(obj, value);
  }
  else if constexpr (kind == otn_kind::tuple)
  {
    ouly::detail::otn_read_tuple<Config>(in, obj);
  }
  else if constexpr (kind == otn_kind::map)
  {
    ouly::detail::otn_read_map<Config>(in, obj);
  }
  else if constexpr (kind == otn_kind::array)
  {
    ouly::detail::otn_read_array<Config>(in, obj);
  }
  else if constexpr (kind == otn_kind::variant)
  {
    ouly::detail::otn_read_variant<Config>(in, obj);
  }
  else if constexpr (kind == otn_kind::boolean)
  {
    in.expect(event_type::boolean);
    obj = in.current().as_bool();
  }
  else if constexpr (kind == otn_kind::number)
  {
    ouly::detail::otn_read_number(in, obj);
  }
  else if constexpr (kind == otn_kind::enumeration)
  {
    std::underlying_type_t<T> value{};
    ouly::detail::otn_read_number(in, value);
    obj = static_cast<T>(value);
  }
  else if constexpr (kind == otn_kind::pointer)
  {
    ouly::detail::otn_read_pointer<Config>(in, obj);
  }
  else if constexpr (kind == otn_kind::optional)
  {
    if (in.current().type_ == event_type::null)
    {
      obj.reset();
      return;
    }
    obj.emplace();
    read_value<Config>(in, *obj);
  }
  else if constexpr (kind == otn_kind::monostate)
  {
    in.expect(event_type::null);
  }
}

} // namespace ouly::otn
