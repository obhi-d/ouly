// SPDX-License-Identifier: MIT

#pragma once

/**
 * @file otn.hpp
 * @brief Reads and writes C++ objects as OTN (OULY Text Notation) through reflection.
 *
 * docs/otn.md specifies the language and how C++ types map to it. ouly/dsl/otn.hpp has the reader and the writer
 * underneath, for text whose shape is known only at runtime.
 */

#include "ouly/serializers/detail/otn_input.hpp"
#include "ouly/serializers/detail/otn_output.hpp"
#include "ouly/serializers/detail/otn_types.hpp"
#include <string>
#include <string_view>
#include <utility>

namespace ouly::detail
{

template <typename Config, typename T>
auto otn_to_string(T const& obj, otn_type_table const* types) -> std::string
{
  static_assert(otn_is_root<T>, "An OTN document is a struct or a map with string keys: put this type in a struct");
  ouly::otn::writer out;
  out.set_types(types);
  if constexpr (otn_is_object_map<T>())
  {
    otn_write_object_map_items<Config>(out, obj);
  }
  else
  {
    otn_write_named_fields(out, otn_field_names<Config, T>(), &otn_write_field<Config, T>, &obj);
  }
  return out.str();
}

template <typename Config, typename T>
void otn_from_string(T& obj, std::string_view data, otn_type_table const* types, ouly::otn::warning_sink warn)
{
  static_assert(otn_is_root<T>, "An OTN document is a struct or a map with string keys: put this type in a struct");
  ouly::otn::reader in(data, std::move(warn));
  in.set_types(types);
  otn_read_document(
   in,
   [](ouly::otn::reader& source, void* object) -> void
   {
     ouly::otn::read_value<Config>(source, *static_cast<T*>(object));
   },
   &obj);
}

} // namespace ouly::detail

namespace ouly::otn
{

/**
 * @brief The types an ouly::runtime_type may hold, each under the tag that names it in the text
 *
 * @tparam Config The serialization configuration, the same as in the from_string and to_string calls
 */
template <typename Config = ouly::config<>>
class type_registry : public ouly::detail::otn_type_table
{
public:
  template <typename T>
  void bind(std::string_view name)
  {
    bind<T>(name, ouly::type_id{ouly::type_hash<T>()});
  }

  /**
   * @brief Binds a type to a name and to the id that a runtime_type stores
   * @throws std::invalid_argument when the name cannot be a tag, or when the name or the id is taken
   */
  template <typename T>
  void bind(std::string_view name, ouly::type_id id)
  {
    add({.name_      = std::string(name),
         .id_        = id,
         .type_hash_ = ouly::type_hash<T>(),
         .read_      = [](reader& in, ouly::any& storage) -> void
         {
           ouly::detail::otn_read_alternative<Config>(in, storage.template emplace<T>());
         },
         .write_ = [](writer& out, ouly::any const& storage, std::string_view tag) -> bool
         {
           auto const* value = storage.template get_if<T>();
           if (value == nullptr)
           {
             return false;
           }
           ouly::detail::otn_write_alternative<Config>(out, *value, tag);
           return true;
         }});
  }
};

/**
 * @brief Writes a struct or a map with string keys as an OTN document
 *
 * @throws std::runtime_error when the object nests deeper than max_depth or holds a runtime type that is not bound
 */
template <typename Class, typename Config = ouly::config<>>
auto to_string(Class const& obj) -> std::string
{
  return ouly::detail::otn_to_string<Config>(obj, nullptr);
}

template <typename Class, typename Config = ouly::config<>>
auto to_string(Class const& obj, type_registry<Config> const& registry) -> std::string
{
  return ouly::detail::otn_to_string<Config>(obj, &registry);
}

/**
 * @brief Reads an OTN document into a struct or a map with string keys
 *
 * Fields the document leaves out keep the value they have in @p obj.
 *
 * ## Usage Example:
 *
 * ```cpp
 * struct settings
 * {
 *   std::string        name;
 *   std::array<int, 2> size{};
 * };
 *
 * settings loaded;
 * ouly::otn::from_string(loaded, R"(name = "main", size = [1280, 720])",
 *                        [](ouly::otn::warning const& w) { log(w.where_.line_, w.message_); });
 * ```
 *
 * @param warn Receives the fields the object does not have
 * @throws ouly::otn::error with the line and column; @p obj may then be read in part
 */
template <typename Class, typename Config = ouly::config<>>
void from_string(Class& obj, std::string_view data, warning_sink warn = {})
{
  ouly::detail::otn_from_string<Config>(obj, data, nullptr, std::move(warn));
}

template <typename Class, typename Config = ouly::config<>>
void from_string(Class& obj, std::string_view data, type_registry<Config> const& registry, warning_sink warn = {})
{
  ouly::detail::otn_from_string<Config>(obj, data, &registry, std::move(warn));
}

} // namespace ouly::otn
