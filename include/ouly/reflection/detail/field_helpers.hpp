// SPDX-License-Identifier: MIT
#pragma once

#include "ouly/reflection/detail/aggregate.hpp"
#include "ouly/reflection/detail/deduced_types.hpp"
#include "ouly/reflection/detail/derived_concepts.hpp"

#include <array>
#include <cstddef>
#include <source_location>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

namespace ouly::detail
{

/**
 * @brief This function iterates over members registered by bind
 * @param fn A lambda accepting the instance of the object, a type info and the member index. The type info has a value
 * method to access the internal member given the instance of the object
 */
template <ExplicitlyReflected Class, typename Fn>
void for_each_field(Fn fn, Class& obj)
{
  using ClassType = std::remove_const_t<Class>;
  static_assert(field_count<ClassType> > 0, "Invalid tuple size");
  return [&]<std::size_t... I>(std::index_sequence<I...>, auto tup) -> void
  {
    (fn(obj, std::get<I>(tup), std::integral_constant<std::size_t, I>()), ...);
  }(std::make_index_sequence<field_count<ClassType>>(), reflect<ClassType>());
}

/**
 * @brief This function iterates over members registered by bind without the class object specified
 * @param fn A lambda accepting a type info and the member index. The type info has a value method to access the
 * internal member given the instance of the object
 */
template <ExplicitlyReflected Class, typename Fn>
void for_each_field(Fn fn)
{
  using ClassType = std::remove_const_t<Class>;
  static_assert(field_count<ClassType> > 0, "Invalid tuple size");
  return [&]<std::size_t... I>(std::index_sequence<I...>, auto tup) -> void
  {
    (fn(std::get<I>(tup), std::integral_constant<std::size_t, I>()), ...);
  }(std::make_index_sequence<field_count<ClassType>>(), reflect<ClassType>());
}

template <ExplicitlyReflected Class, std::size_t I>
constexpr auto field_at() noexcept
{
  using ClassType = std::remove_const_t<Class>;
  static_assert(field_count<ClassType> > 0, "Invalid tuple size");
  return std::get<I>(reflect<ClassType>());
}

template <typename T>
struct field_ref
{
  // NOLINTNEXTLINE
  T& member_;
};

template <class T>
field_ref(T&) -> field_ref<T>;

template <std::size_t I, typename M>
struct field_slot
{
  field_ref<M> ref_;
};

template <typename Indices, typename... M>
struct field_slots;

/**
 * @brief References to every field of an aggregate. A slot is found by base class deduction, which is much cheaper to
 * compile than std::tuple for wide structs.
 */
template <std::size_t... I, typename... M>
struct field_slots<std::index_sequence<I...>, M...> : field_slot<I, M>...
{};

struct field_slots_builder
{
  // Only refers to the fields, so there is nothing to forward
  template <typename... Args>
  // NOLINTNEXTLINE(cppcoreguidelines-missing-std-forward)
  constexpr auto operator()(Args&&... args) const noexcept
  {
    return build(std::make_index_sequence<sizeof...(Args)>{}, args...);
  }

private:
  template <std::size_t... I, typename... M>
  static constexpr auto build(std::index_sequence<I...> /*unused*/, M&... members) noexcept
   -> field_slots<std::index_sequence<I...>, M...>
  {
    return {field_slot<I, M>{field_ref<M>{members}}...};
  }
};

template <std::size_t I, typename M>
constexpr auto field_slot_at(field_slot<I, M> const& slot) noexcept -> field_ref<M>
{
  return slot.ref_;
}

template <Aggregate T>
constexpr auto get_field_slots(T& ref) noexcept
{
  return aggregate_lookup(field_slots_builder{}, ref);
}

template <typename T, auto A>
[[nodiscard]] consteval auto function_name_member() noexcept -> std::string_view
{
  return std::source_location::current().function_name();
}

template <typename T>
[[nodiscard]] consteval auto function_name_type() noexcept -> std::string_view
{
  return std::source_location::current().function_name();
}

template <typename T, auto const A>
consteval auto deduce_field_name() -> decltype(auto)
{
#if __cpp_lib_source_location >= 201907L
#ifdef _MSC_VER
  constexpr auto name = std::string_view{std::source_location::current().function_name()};
#elif defined(__clang__)
  constexpr auto name = function_name_member<T, &A.member_>();
#else
  constexpr auto name = function_name_member<T, &A.member_>();
#endif
#elif defined(_MSC_VER)
  constexpr auto name = std::string_view{__FUNCSIG__};
#else
  constexpr auto name = std::string_view{__PRETTY_FUNCTION__};
#endif
#ifdef __clang__
  constexpr auto beg_mem     = name.substr(name.find("A ="));
  constexpr auto end_mem     = beg_mem.substr(0, beg_mem.find_first_of(']'));
  constexpr auto member_name = end_mem.substr(end_mem.find_last_of('.') + 1);
#elif defined(_MSC_VER)
  constexpr auto beg_mem     = name.substr(name.rfind("->") + 2);
  constexpr auto member_name = beg_mem.substr(0, beg_mem.find_first_of(">}("));
#elif defined(__GNUC__)
  constexpr auto beg_mem     = name.substr(name.find("A ="));
  constexpr auto end_mem     = beg_mem.substr(0, beg_mem.find_first_of(';') - 1);
  constexpr auto member_name = end_mem.substr(end_mem.find_last_of(':') + 1);
#endif
  constexpr std::size_t length = member_name.size();
  return string_literal<length + 1>{member_name.data()};
}

template <Aggregate T>
struct field_names_factory
{
  static constexpr auto slots = aggregate_lookup<T>(field_slots_builder{});
};

/**
 * @brief Static storage for the views returned by get_field_names
 */
template <Aggregate T, std::size_t I>
inline constexpr auto field_name_literal = deduce_field_name<T, field_slot_at<I>(field_names_factory<T>::slots)>();

template <Aggregate T>
consteval auto get_field_names() noexcept
{
  return []<std::size_t... I>(std::index_sequence<I...>) constexpr
  {
    return std::array<std::string_view, sizeof...(I)>{static_cast<std::string_view>(field_name_literal<T, I>)...};
  }(std::make_index_sequence<aggregate_field_count<T>>{});
}

template <Aggregate T>
consteval auto get_field_ptr_types() noexcept -> decltype(auto)
{
  return aggregate_lookup<T>(
   [](auto... args) constexpr -> decltype(auto)
   {
     using type = std::tuple<std::add_pointer_t<std::remove_cvref_t<decltype(args)>>...>;
     return type();
   });
}

template <Aggregate T>
using field_ptr_types = std::remove_cvref_t<decltype(get_field_ptr_types<T>())>;

template <Aggregate T>
consteval auto get_field_cptr_types() noexcept -> decltype(auto)
{
  return aggregate_lookup<T>(
   [](auto... args) constexpr -> decltype(auto)
   {
     using type = std::tuple<std::add_pointer_t<std::remove_cvref_t<decltype(args)> const>...>;
     return type();
   });
}

template <Aggregate T>
using field_cptr_types = std::remove_cvref_t<decltype(get_field_cptr_types<T>())>;

template <Aggregate T>
consteval auto get_field_types() noexcept -> decltype(auto)
{
  return aggregate_lookup<T>(
   []<typename... Args>(Args...) constexpr -> decltype(auto)
   {
     using type = std::tuple<std::remove_cvref_t<Args>...>;
     return type();
   });
}

template <Aggregate T>
using field_types = std::remove_cvref_t<decltype(get_field_types<T>())>;

template <Aggregate T>
constexpr auto get_field_refs(T& ref) noexcept -> decltype(auto)
{
  return aggregate_lookup(
   []<typename... Args>(Args&&... args) constexpr -> decltype(auto)
   {
     return std::make_tuple(std::forward<Args>(args)...);
   },
   ref);
}

template <auto I, Aggregate T>
constexpr auto get_field_ref(T& ref) noexcept -> auto&
{
  return field_slot_at<I>(get_field_slots(ref)).member_;
}

template <auto I, Aggregate T>
using field_type = std::remove_cvref_t<decltype(get_field_ref<I>(std::declval<T&>()))>;

template <typename Transform>
auto transform_field_name(std::string_view name) -> std::string
{
  return std::string{Transform::transform(name)};
}

template <Aggregate T, typename Transform>
auto get_cached_field_names() -> auto const&
{
  [[maybe_unused]] constexpr auto raw_names = get_field_names<T>();

  static auto field_names = [&]<std::size_t... I>(std::index_sequence<I...>)
  {
    return std::array<std::string, sizeof...(I)>{transform_field_name<Transform>(raw_names[I])...};
  }(std::make_index_sequence<aggregate_field_count<T>>{});

  return field_names;
}

} // namespace ouly::detail
