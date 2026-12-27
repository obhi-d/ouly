// SPDX-License-Identifier: MIT

#pragma once

/**
 * @file otn.hpp
 * @brief Reader and writer for OTN (OULY Text Notation), usable without reflection.
 *
 * The language is specified in docs/otn.md. ouly/serializers/otn.hpp reads and writes C++ objects on top of this.
 */

#include "ouly/utility/common.hpp"
#include "ouly/utility/from_chars.hpp"
#include <array>
#include <charconv>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <vector>

namespace ouly::otn
{
class reader;
} // namespace ouly::otn

namespace ouly::detail
{
class otn_type_table;
struct otn_field_table;

/** Reads the items of the current object, or of the document, into the fields of the table */
OULY_API void otn_read_fields(ouly::otn::reader& in, otn_field_table const& table, void* object);
} // namespace ouly::detail

namespace ouly::otn
{

/** Objects and arrays may nest this deep, in a file that is read and in one that is written */
inline constexpr std::uint32_t max_depth = 128;

/** A `struct` line may name this many fields */
inline constexpr std::uint32_t max_declared_fields = 256;

/**
 * @brief A place in the document, both counted from 1. The column counts bytes.
 */
struct position
{
  std::uint32_t line_   = 1;
  std::uint32_t column_ = 1;

  auto operator==(position const&) const -> bool = default;
};

[[nodiscard]] OULY_API auto format_error(position where, std::string_view message) -> std::string;

/**
 * @brief Thrown for text that breaks the language or does not fit the object it is read into
 *
 * what() starts with the line and the column.
 */
class error : public std::runtime_error
{
public:
  error(position where, std::string_view message) : std::runtime_error(format_error(where, message)), where_(where) {}

  [[nodiscard]] auto where() const noexcept -> position
  {
    return where_;
  }

private:
  position where_;
};

/**
 * @brief Text that was read but not used, such as a field the object does not have
 */
struct warning
{
  position    where_;
  std::string message_;
};

using warning_sink = std::function<void(warning const&)>;

enum class event_type : std::uint8_t
{
  begin_object, ///< event::text_ holds the tag, which may be empty
  end_object,
  begin_array,
  end_array,
  string,  ///< event::text_ holds the text without quotes and with its escapes replaced
  word,    ///< event::text_ holds a name that stands without quotes
  number,  ///< event::text_ holds the number as written, see to_number()
  boolean, ///< event::text_ holds `true` or `false`
  null,
  end_of_document
};

/**
 * @brief One step of a document. The views last until the next event is read.
 */
struct event
{
  static constexpr std::uint32_t no_slot = std::numeric_limits<std::uint32_t>::max();

  event_type       type_          = event_type::begin_object;
  bool             key_in_place_  = true;    ///< key_ points into the document, not into a buffer of the reader
  bool             text_in_place_ = true;    ///< text_ points into the document, not into a buffer of the reader
  std::uint32_t    slot_          = no_slot; ///< Place in the `struct` line, for a value that is given by position
  std::string_view key_;                     ///< Name of an object's item, from the `struct` line when by position
  std::string_view text_;
  position         key_where_; ///< Where the item starts
  position         where_;     ///< Where the value starts

  [[nodiscard]] auto as_bool() const noexcept -> bool
  {
    return text_ == "true";
  }
};

/**
 * @brief Pull reader: every call to next() returns the next event of the document
 *
 * It checks the syntax and resolves values given by position to the names of their `struct` line. Checks that need the
 * type, such as a name given twice, are left to the caller.
 *
 * The document itself is an object: it is the current event of a new reader and ends with event_type::end_of_document.
 * The text must outlive the reader.
 *
 * ## Usage Example:
 *
 * ```cpp
 * ouly::otn::reader in(text);
 * while (in.next_item())
 * {
 *   if (in.current().key_ == "nodes")
 *   {
 *     in.expect(ouly::otn::event_type::begin_array);
 *     while (in.next_item())
 *     {
 *       read_node(in);
 *     }
 *   }
 *   else
 *   {
 *     in.skip();
 *   }
 * }
 * ```
 */
class reader
{
public:
  explicit OULY_API reader(std::string_view text, warning_sink warn = {});
  OULY_API ~reader() noexcept;

  reader(reader const&)                    = delete;
  reader(reader&&)                         = delete;
  auto operator=(reader const&) -> reader& = delete;
  auto operator=(reader&&) -> reader&      = delete;

  [[nodiscard]] auto current() const noexcept -> event const&
  {
    return event_;
  }

  /**
   * @brief Reads one event. After the end of the document it keeps returning that end.
   */
  OULY_API auto next() -> event const&;

  /**
   * @brief Reads one event of the innermost open object or array
   * @return false when that object, array or document has ended
   */
  auto next_item() -> bool
  {
    auto const type = next().type_;
    return type != event_type::end_object && type != event_type::end_array && type != event_type::end_of_document;
  }

  /**
   * @brief Skips the rest of the current value: up to its end for an object or an array, nothing for any other value
   */
  OULY_API void skip();

  /**
   * @brief Fails unless the current event has this type
   */
  void expect(event_type type) const
  {
    if (event_.type_ != type)
    {
      fail_type(type);
    }
  }

  /**
   * @brief Throws an error placed at the current value
   */
  [[noreturn]] OULY_API void fail(std::string_view message) const;

  OULY_API void warn(position where, std::string_view message) const;

  /**
   * @brief Sets the names of the types a runtime_type may hold. The table must outlive the reader.
   */
  void set_types(ouly::detail::otn_type_table const* types) noexcept
  {
    types_ = types;
  }

  [[nodiscard]] auto types() const noexcept -> ouly::detail::otn_type_table const*
  {
    return types_;
  }

private:
  struct declared_field
  {
    std::string_view name_;
    position         where_;
  };

  struct declaration
  {
    std::string_view name_;
    std::uint32_t    first_field_ = 0;
    std::uint32_t    field_count_ = 0;
  };

  static constexpr std::uint32_t no_declaration = std::numeric_limits<std::uint32_t>::max();

  struct frame
  {
    std::string_view tag_;
    position         where_;
    std::uint32_t    declaration_ = no_declaration;
    std::uint32_t    positional_  = 0;
    bool             is_array_    = false;
    bool             has_items_   = false;
    bool             has_named_   = false;
  };

  struct gap
  {
    bool     separates_ = false;
    bool     has_comma_ = false;
    position comma_;
  };

  /** Where each field of a declaration lives in one C++ type, resolved once for the pair */
  struct binding
  {
    void const*   type_        = nullptr;
    std::uint32_t declaration_ = 0;
    std::uint32_t first_slot_  = 0;
  };

  friend void ouly::detail::otn_read_fields(reader& in, ouly::detail::otn_field_table const& table, void* object);

  [[nodiscard]] auto position_of(char const* at) const noexcept -> position;
  [[nodiscard]] auto here() const noexcept -> position;
  [[nodiscard]] auto next_is(char c) const noexcept -> bool;

  void               skip_blanks() noexcept;
  auto               skip_gap() -> gap;
  void               check_gap(gap const& between, bool has_items) const;
  auto               scan_word() noexcept -> std::string_view;
  auto               scan_string(bool& has_escapes) -> std::string_view;
  auto               scan_number() -> std::string_view;
  void               scan_digits(char const*& at) const;
  void               scan_decimal(char const*& at) const;
  [[nodiscard]] auto scan_code_unit(char const* escape, char const* end) const -> std::uint32_t;
  auto               decode(std::string_view raw, std::string& buffer) const -> std::string_view;

  auto read_declaration() -> bool;
  void read_declared_names(declaration& decl, position opened);
  void read_item();
  void read_key(std::string_view key);
  void read_value();
  void set_word(std::string_view word);
  void set_string(std::string_view raw, bool has_escapes);
  void take_slot();
  void open(event_type type, std::string_view tag);
  void close();
  void end_document();

  [[nodiscard]] auto find_declaration(std::string_view name) const noexcept -> std::uint32_t;
  auto               bind(ouly::detail::otn_field_table const& table) -> std::uint32_t;

  [[noreturn]] OULY_API void fail_type(event_type type) const;
  [[noreturn]] void          fail_character() const;

  char const*                         cursor_           = nullptr;
  char const*                         end_              = nullptr;
  char const*                         line_start_       = nullptr;
  std::uint32_t                       line_             = 1;
  std::uint32_t                       depth_            = 0;
  std::uint32_t                       slot_declaration_ = no_declaration; ///< The struct line behind event::slot_
  event                               event_;
  std::array<frame, max_depth + 1U>   frames_;
  std::string                         key_buffer_;
  std::string                         text_buffer_;
  std::vector<declaration>            declarations_;
  std::vector<declared_field>         declared_fields_;
  std::vector<binding>                bindings_;
  std::vector<std::uint32_t>          slots_;
  warning_sink                        warn_;
  ouly::detail::otn_type_table const* types_ = nullptr;
};

/**
 * @brief Deterministic writer: the same calls always give the same text
 *
 * Containers that fit go on one line; longer ones, and arrays of objects, put each item on its own line. Values without
 * a name must come before the named ones, inside an object whose tag was declared.
 *
 * ## Usage Example:
 *
 * ```cpp
 * ouly::otn::writer out;
 * out.key("offset");
 * out.begin_array();
 * out.number(1);
 * out.number(2.5F);
 * out.end_array();
 * out.str(); // offset = [1, 2.5]
 * ```
 */
class writer
{
public:
  OULY_API writer();
  OULY_API ~writer() noexcept;

  writer(writer const&)                    = delete;
  writer(writer&&)                         = delete;
  auto operator=(writer const&) -> writer& = delete;
  auto operator=(writer&&) -> writer&      = delete;

  /**
   * @brief Adds a `struct` line, once per name
   * @return true when an object tagged @p name may give the values of these fields by position; false when the name
   * already stands for other fields, or when the language cannot declare them
   */
  OULY_API auto declare(std::string_view name, std::span<std::string_view const> fields) -> bool;

  OULY_API void begin_object(std::string_view tag = {});
  OULY_API void end_object();
  OULY_API void begin_array();
  OULY_API void end_array();

  /** @brief Starts a named item, in an object or at the root */
  OULY_API void key(std::string_view name);

  OULY_API void string(std::string_view text);

  /** @brief Writes a name, such as an enum value: without quotes when the language allows it */
  OULY_API void word(std::string_view name);

  OULY_API void boolean(bool value);
  OULY_API void null();
  OULY_API void number(float value);
  OULY_API void number(double value);

  template <std::integral T>
  void number(T value)
  {
    if constexpr (std::is_signed_v<T>)
    {
      signed_number(value);
    }
    else
    {
      unsigned_number(value);
    }
  }

  /**
   * @brief The document: the `struct` lines, then the fields
   */
  [[nodiscard]] OULY_API auto str() const -> std::string;

  /**
   * @brief Sets the names of the types a runtime_type may hold. The table must outlive the writer.
   */
  void set_types(ouly::detail::otn_type_table const* types) noexcept
  {
    types_ = types;
  }

  [[nodiscard]] auto types() const noexcept -> ouly::detail::otn_type_table const*
  {
    return types_;
  }

private:
  enum class item : std::uint8_t
  {
    scalar,
    array,
    object
  };

  struct frame
  {
    std::size_t open_           = 0; ///< Offset of the bracket
    std::size_t last_separator_ = 0; ///< In a packed array, where the line can still be broken
    std::size_t first_break_    = 0; ///< Index into separators_ of the first one of this frame
    bool        is_array_       = false;
    bool        has_items_      = false;
    bool        packed_         = false; ///< An array of scalars only: it fills its lines
  };

  struct declaration
  {
    std::string              name_;
    std::vector<std::string> fields_;
  };

  OULY_API void signed_number(std::int64_t value);
  OULY_API void unsigned_number(std::uint64_t value);

  void begin_item(item kind);
  void scalar(std::string_view text);
  void open(char bracket);
  void close(std::string_view bracket);
  void quote(std::string_view text);
  void new_line(std::size_t indent);
  void break_outermost();
  void fit(std::size_t extra);

  std::string                         text_;
  std::string                         tail_;
  std::string                         declaration_lines_;
  std::vector<frame>                  frames_;
  std::vector<std::size_t>            separators_; ///< Offsets of the separators in the frames still on one line
  std::vector<declaration>            declarations_;
  std::size_t                         line_start_ = 0;
  std::size_t                         broken_     = 1; ///< The outermost frames, which have an item per line
  bool                                after_key_  = false;
  ouly::detail::otn_type_table const* types_      = nullptr;
};

/**
 * @brief Whether the text can stand without quotes as a key, a tag or an enum value
 */
[[nodiscard]] constexpr auto is_identifier(std::string_view text) noexcept -> bool
{
  auto const is_letter = [](char c) -> bool
  {
    return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
  };

  if (text.empty() || !is_letter(text.front()))
  {
    return false;
  }
  for (char const c : text)
  {
    if (!is_letter(c) && (c < '0' || c > '9'))
    {
      return false;
    }
  }
  return text != "true" && text != "false" && text != "null" && text != "inf" && text != "nan";
}

[[nodiscard]] OULY_API auto to_signed(std::string_view text, std::int64_t min, std::int64_t max,
                                      std::int64_t& value) noexcept -> bool;
[[nodiscard]] OULY_API auto to_unsigned(std::string_view text, std::uint64_t max, std::uint64_t& value) noexcept
 -> bool;

/**
 * @brief Converts the text of a number event
 * @return false when the text is no integer of this type or does not fit it; @p value is then unchanged
 */
template <std::integral T>
[[nodiscard]] auto to_number(std::string_view text, T& value) noexcept -> bool
{
  using limits = std::numeric_limits<T>;
  if constexpr (std::is_signed_v<T>)
  {
    std::int64_t result = 0;
    if (!to_signed(text, limits::min(), limits::max(), result))
    {
      return false;
    }
    value = static_cast<T>(result);
  }
  else
  {
    std::uint64_t result = 0;
    if (!to_unsigned(text, limits::max(), result))
    {
      return false;
    }
    value = static_cast<T>(result);
  }
  return true;
}

/**
 * @brief Converts the text of a number event
 *
 * A template because some standard libraries have no floating point std::from_chars, and only the including code knows
 * whether fast_float is available.
 *
 * @return false when the number does not fit the type; @p value is then unchanged
 */
template <std::floating_point T>
[[nodiscard]] auto to_number(std::string_view text, T& value) noexcept -> bool
{
  using parsed_type = std::conditional_t<std::same_as<T, float>, float, double>;

  constexpr auto infinity = std::numeric_limits<T>::infinity();
  if (text == "nan")
  {
    value = std::numeric_limits<T>::quiet_NaN();
    return true;
  }
  if (text == "inf" || text == "-inf")
  {
    value = text.front() == '-' ? -infinity : infinity;
    return true;
  }
  if (std::uint64_t hex = 0; text.starts_with("0x"))
  {
    bool const fits = to_number(text, hex);
    value           = fits ? static_cast<T>(hex) : value;
    return fits;
  }

  parsed_type       result = {};
  char const* const end    = text.data() + text.size();
  auto const        parsed = [&]()
  {
    if constexpr (ouly::detail::has_fast_float)
    {
      return fast_float::from_chars(text.data(), end, result);
    }
    else
    {
      return std::from_chars(text.data(), end, result);
    }
  }();
  if (parsed.ec != std::errc{} || parsed.ptr != end)
  {
    return false;
  }
  value = static_cast<T>(result);
  return true;
}

} // namespace ouly::otn
