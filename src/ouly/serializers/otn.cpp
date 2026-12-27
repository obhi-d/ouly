// SPDX-License-Identifier: MIT

#include "ouly/dsl/otn.hpp"
#include "ouly/serializers/detail/otn_input.hpp"
#include "ouly/serializers/detail/otn_output.hpp"
#include "ouly/serializers/detail/otn_types.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <iterator>
#include <new>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ouly::otn
{

auto reader::bind(ouly::detail::otn_field_table const& table) -> std::uint32_t
{
  void const* type  = table.names_.data();
  auto const  index = slot_declaration_;
  for (auto const& known : bindings_)
  {
    if (known.type_ == type && known.declaration_ == index)
    {
      return known.first_slot_;
    }
  }

  auto const& decl       = declarations_[index];
  auto const  first_slot = static_cast<std::uint32_t>(slots_.size());
  for (std::uint32_t i = 0; i < decl.field_count_; ++i)
  {
    auto const& field = declared_fields_[decl.first_field_ + i];
    auto const  found = std::ranges::find(table.names_, field.name_);
    if (found == table.names_.end())
    {
      warn(field.where_, "unknown field '" + std::string(field.name_) + "' in struct '" + std::string(decl.name_) +
                          "'; its values are skipped");
    }
    slots_.push_back(static_cast<std::uint32_t>(found - table.names_.begin()));
  }
  bindings_.push_back({.type_ = type, .declaration_ = index, .first_slot_ = first_slot});
  return first_slot;
}

} // namespace ouly::otn

namespace ouly::detail
{

namespace
{

constexpr std::size_t word_bits = 64;

/** The names are usually in the order of the fields, so the search starts where the last one ended */
auto find_field(std::span<std::string_view const> names, std::string_view name, std::size_t hint) noexcept
 -> std::size_t
{
  for (std::size_t i = hint; i < names.size(); ++i)
  {
    if (names[i] == name)
    {
      return i;
    }
  }
  for (std::size_t i = 0; i < hint; ++i)
  {
    if (names[i] == name)
    {
      return i;
    }
  }
  return names.size();
}

auto name_list(std::span<std::string const> names) -> std::string
{
  std::string list;
  for (auto const& name : names)
  {
    if (!list.empty())
    {
      list += ", ";
    }
    list += name;
  }
  return list;
}

} // namespace

void otn_read_fields(ouly::otn::reader& in, otn_field_table const& table, void* object)
{
  constexpr std::uint32_t not_bound = ouly::otn::event::no_slot;

  in.expect(ouly::otn::event_type::begin_object);

  std::array<std::uint64_t, otn_max_fields / word_bits> seen{};
  std::uint32_t                                         first_slot = not_bound;
  std::size_t                                           hint       = 0;
  while (in.next_item())
  {
    auto const& item  = in.current();
    std::size_t field = 0;
    if (item.slot_ != ouly::otn::event::no_slot)
    {
      if (first_slot == not_bound)
      {
        first_slot = in.bind(table);
      }
      field = in.slots_[first_slot + item.slot_];
    }
    else
    {
      field = find_field(table.names_, item.key_, hint);
      if (field == table.names_.size())
      {
        in.warn(item.key_where_, "unknown field '" + std::string(item.key_) + "'; its value is skipped");
      }
    }
    if (field == table.names_.size())
    {
      in.skip();
      continue;
    }

    auto&      word = seen[field / word_bits]; // NOLINT(cppcoreguidelines-pro-bounds-constant-array-index)
    auto const bit  = std::uint64_t{1} << (field % word_bits);
    if ((word & bit) != 0)
    {
      throw ouly::otn::error(item.key_where_, "field '" + std::string(item.key_) + "' is given twice");
    }
    word |= bit;
    hint = field + 1U;
    table.read_(in, object, static_cast<std::uint32_t>(field));
  }
}

void otn_read_document(ouly::otn::reader& in, otn_read_root_fn read, void* object)
{
  try
  {
    read(in, object);
  }
  catch (ouly::otn::error const&)
  {
    throw;
  }
  catch (std::bad_alloc const&)
  {
    throw;
  }
  catch (std::exception const& e)
  {
    in.fail(e.what()); // from an ouly::convert or a stream operator of the type
  }
}

auto otn_read_variant_index(ouly::otn::reader& in, std::span<std::string const> tags, std::size_t null_index)
 -> std::size_t
{
  auto const& value = in.current();
  if (value.type_ == ouly::otn::event_type::null && null_index < tags.size())
  {
    return null_index;
  }
  in.expect(ouly::otn::event_type::begin_object);
  if (value.text_.empty())
  {
    in.fail("the object needs a tag that picks its type, one of: " + name_list(tags));
  }
  auto const found = std::ranges::find(tags, value.text_);
  if (found == tags.end())
  {
    in.fail("unknown type '" + std::string(value.text_) + "', expected one of: " + name_list(tags));
  }
  return static_cast<std::size_t>(found - tags.begin());
}

auto otn_read_runtime_type(ouly::otn::reader& in) -> otn_type_table::entry const*
{
  auto const& value = in.current();
  if (value.type_ == ouly::otn::event_type::null)
  {
    return nullptr;
  }
  in.expect(ouly::otn::event_type::begin_object);
  if (value.text_.empty())
  {
    in.fail("the object needs a tag that picks its type");
  }
  auto const* type = in.types() != nullptr ? in.types()->find(value.text_) : nullptr;
  if (type == nullptr)
  {
    in.fail("unknown type '" + std::string(value.text_) + "'");
  }
  return type;
}

void otn_fail_number(ouly::otn::reader const& in, bool is_integer)
{
  auto const& value = in.current();
  in.expect(ouly::otn::event_type::number);
  bool const is_hex = value.text_.starts_with("0x");
  if (is_integer && !is_hex && value.text_.find_first_of(".eEn") != std::string_view::npos)
  {
    in.fail("expected an integer, found " + std::string(value.text_));
  }
  in.fail("number " + std::string(value.text_) + " is out of range for this field");
}

void otn_fail_capacity(ouly::otn::reader const& in, std::size_t capacity)
{
  in.fail("too many values: this array holds " + std::to_string(capacity));
}

void otn_expect_text(ouly::otn::reader const& in, bool allow_word)
{
  if (!allow_word || in.current().type_ != ouly::otn::event_type::word)
  {
    in.expect(ouly::otn::event_type::string);
  }
}

void otn_write_named_fields(ouly::otn::writer& out, std::span<std::string_view const> names, otn_write_field_fn write,
                            void const* object)
{
  for (std::size_t i = 0; i < names.size(); ++i)
  {
    out.key(names[i]);
    write(out, object, static_cast<std::uint32_t>(i));
  }
}

void otn_write_object(ouly::otn::writer& out, std::string_view tag, bool by_position,
                      std::span<std::string_view const> names, otn_write_field_fn write, void const* object)
{
  out.begin_object(tag);
  if (!by_position)
  {
    otn_write_named_fields(out, names, write, object);
  }
  else if (out.declare(tag, names))
  {
    for (std::size_t i = 0; i < names.size(); ++i)
    {
      write(out, object, static_cast<std::uint32_t>(i));
    }
  }
  else
  {
    // Fields that cannot stand in a struct line follow with their names
    std::vector<std::string_view> declared;
    std::ranges::copy_if(names, std::back_inserter(declared), ouly::otn::is_identifier);
    bool const is_declared = declared.size() != names.size() && out.declare(tag, declared);
    for (bool const pass : {true, false})
    {
      for (std::size_t i = 0; i < names.size(); ++i)
      {
        if (pass != (is_declared && ouly::otn::is_identifier(names[i])))
        {
          continue;
        }
        if (!pass)
        {
          out.key(names[i]);
        }
        write(out, object, static_cast<std::uint32_t>(i));
      }
    }
  }
  out.end_object();
}

void otn_write_runtime_type(ouly::otn::writer& out, ouly::type_id id, ouly::any const& value)
{
  if (!value.has_value())
  {
    out.null();
    return;
  }
  auto const* type = out.types() != nullptr ? out.types()->find(id) : nullptr;
  if (type == nullptr)
  {
    throw std::runtime_error("otn: no type is bound to the id " + std::to_string(id.id_));
  }
  if (!type->write_(out, value, type->name_))
  {
    throw std::runtime_error("otn: the runtime type '" + type->name_ + "' holds a value of another type");
  }
}

auto otn_alternative_tag(std::string_view name, std::string_view struct_name, std::size_t index) -> std::string
{
  if (ouly::otn::is_identifier(name))
  {
    return std::string(name);
  }
  if (!struct_name.empty())
  {
    return std::string(struct_name);
  }
  return "_" + std::to_string(index);
}

void otn_type_table::add(entry added)
{
  if (!ouly::otn::is_identifier(added.name_))
  {
    throw std::invalid_argument("otn: '" + added.name_ + "' cannot name a type");
  }
  if (find(added.name_) != nullptr || std::ranges::any_of(entries_,
                                                          [&added](entry const& other) -> bool
                                                          {
                                                            return other.id_.id_ == added.id_.id_;
                                                          }))
  {
    throw std::invalid_argument("otn: the type '" + added.name_ + "' is bound twice");
  }
  entries_.push_back(std::move(added));
}

auto otn_type_table::find(std::string_view name) const noexcept -> entry const*
{
  auto const found = std::ranges::find(entries_, name, &entry::name_);
  return found != entries_.end() ? &*found : nullptr;
}

auto otn_type_table::find(ouly::type_id id) const noexcept -> entry const*
{
  auto found = std::ranges::find_if(entries_,
                                    [id](entry const& type) -> bool
                                    {
                                      return type.id_.id_ == id.id_;
                                    });
  if (found == entries_.end())
  {
    found = std::ranges::find(entries_, id.id_, &entry::type_hash_);
  }
  return found != entries_.end() ? &*found : nullptr;
}

} // namespace ouly::detail
