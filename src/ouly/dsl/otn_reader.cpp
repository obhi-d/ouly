// SPDX-License-Identifier: MIT

#include "ouly/dsl/otn.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace ouly::otn
{

namespace
{

constexpr std::uint8_t class_letter      = 1U << 0U; // starts a word
constexpr std::uint8_t class_digit       = 1U << 1U;
constexpr std::uint8_t class_hex         = 1U << 2U;
constexpr std::uint8_t class_blank       = 1U << 3U;
constexpr std::uint8_t class_string_stop = 1U << 4U; // cannot stand in a string as it is

constexpr std::string_view byte_order_mark = "\xEF\xBB\xBF";

constexpr std::uint8_t first_printable = 0x20;
constexpr std::uint8_t first_non_ascii = 0x7F;

constexpr int hex_base = 16;

constexpr std::size_t byte_count = 256;

consteval auto make_classes() -> std::array<std::uint8_t, byte_count>
{
  std::array<std::uint8_t, byte_count> classes{};

  auto const add = [&classes](unsigned char first, unsigned char last, std::uint8_t bits) -> void
  {
    for (std::size_t c = first; c <= last; ++c)
    {
      classes.at(c) = static_cast<std::uint8_t>(classes.at(c) | bits);
    }
  };
  add('a', 'z', class_letter);
  add('A', 'Z', class_letter);
  add('_', '_', class_letter);
  add('0', '9', class_digit | class_hex);
  add('a', 'f', class_hex);
  add('A', 'F', class_hex);
  add(' ', ' ', class_blank);
  add('\t', '\t', class_blank);
  add('\r', '\r', class_blank);
  add('\0', first_printable - 1, class_string_stop);
  add('"', '"', class_string_stop);
  add('\\', '\\', class_string_stop);
  return classes;
}

constexpr auto classes = make_classes();

constexpr auto is(char c, std::uint8_t bits) noexcept -> bool
{
  return (classes[static_cast<unsigned char>(c)] & bits) != 0; // NOLINT
}

auto quoted(std::string_view name) -> std::string
{
  std::string text;
  text.reserve(name.size() + 2U);
  text += '\'';
  text += name;
  text += '\'';
  return text;
}

auto describe(event_type type) -> std::string_view
{
  switch (type)
  {
  case event_type::begin_object:
    return "an object";
  case event_type::end_object:
    return "the end of an object";
  case event_type::begin_array:
    return "an array";
  case event_type::end_array:
    return "the end of an array";
  case event_type::string:
    return "a string";
  case event_type::word:
    return "a name";
  case event_type::number:
    return "a number";
  case event_type::boolean:
    return "true or false";
  case event_type::null:
    return "null";
  case event_type::end_of_document:
  default:
    return "the end of the document";
  }
}

void append_utf8(std::string& buffer, std::uint32_t code)
{
  constexpr std::uint32_t one_byte     = 0x80;
  constexpr std::uint32_t two_bytes    = 0x800;
  constexpr std::uint32_t three_bytes  = 0x10000;
  constexpr std::uint32_t lead_two     = 0xC0;
  constexpr std::uint32_t lead_three   = 0xE0;
  constexpr std::uint32_t lead_four    = 0xF0;
  constexpr std::uint32_t payload      = 0x3F;
  constexpr std::uint32_t payload_bits = 6;

  auto const lead = [&](std::uint32_t mark, std::uint32_t shift) -> void
  {
    buffer += static_cast<char>(mark | (code >> shift));
  };
  auto const follow = [&](std::uint32_t shift) -> void
  {
    buffer += static_cast<char>(one_byte | ((code >> shift) & payload));
  };

  if (code < one_byte)
  {
    buffer += static_cast<char>(code);
  }
  else if (code < two_bytes)
  {
    lead(lead_two, payload_bits);
    follow(0);
  }
  else if (code < three_bytes)
  {
    lead(lead_three, 2U * payload_bits);
    follow(payload_bits);
    follow(0);
  }
  else
  {
    lead(lead_four, 3U * payload_bits);
    follow(2U * payload_bits);
    follow(payload_bits);
    follow(0);
  }
}

} // namespace

auto format_error(position where, std::string_view message) -> std::string
{
  std::string text = "line ";
  text += std::to_string(where.line_);
  text += ", column ";
  text += std::to_string(where.column_);
  text += ": ";
  text += message;
  return text;
}

auto to_signed(std::string_view text, std::int64_t min, std::int64_t max, std::int64_t& value) noexcept -> bool
{
  bool const  is_hex = text.starts_with("0x");
  auto const  digits = is_hex ? text.substr(2) : text;
  auto const* end    = digits.data() + digits.size();
  auto        result = std::int64_t{};
  auto const [ptr, code] =
   is_hex ? std::from_chars(digits.data(), end, result, hex_base) : std::from_chars(digits.data(), end, result);
  if (code != std::errc{} || ptr != end || result < min || result > max)
  {
    return false;
  }
  value = result;
  return true;
}

auto to_unsigned(std::string_view text, std::uint64_t max, std::uint64_t& value) noexcept -> bool
{
  bool const  is_hex = text.starts_with("0x");
  auto const  digits = is_hex ? text.substr(2) : text;
  auto const* end    = digits.data() + digits.size();
  auto        result = std::uint64_t{};
  auto const [ptr, code] =
   is_hex ? std::from_chars(digits.data(), end, result, hex_base) : std::from_chars(digits.data(), end, result);
  if (code != std::errc{} || ptr != end || result > max)
  {
    return false;
  }
  value = result;
  return true;
}

reader::reader(std::string_view text, warning_sink warn) : warn_(std::move(warn))
{
  if (text.starts_with(byte_order_mark))
  {
    text.remove_prefix(byte_order_mark.size());
  }
  cursor_     = text.data();
  end_        = text.data() + text.size();
  line_start_ = cursor_;
}

reader::~reader() noexcept = default;

auto reader::position_of(char const* at) const noexcept -> position
{
  return {.line_ = line_, .column_ = static_cast<std::uint32_t>(at - line_start_) + 1U};
}

auto reader::here() const noexcept -> position
{
  return position_of(cursor_);
}

auto reader::next_is(char c) const noexcept -> bool
{
  return cursor_ != end_ && *cursor_ == c;
}

void reader::fail(std::string_view message) const
{
  throw error(event_.where_, message);
}

void reader::fail_type(event_type type) const
{
  std::string message = "expected ";
  message += describe(type);
  message += ", found ";
  message += describe(event_.type_);
  if (event_.type_ == event_type::word)
  {
    message += ' ';
    message += quoted(event_.text_);
    if (type == event_type::string)
    {
      message += "; text needs quotes";
    }
  }
  fail(message);
}

void reader::fail_character() const
{
  auto const byte = static_cast<unsigned char>(*cursor_);
  if (byte >= first_printable && byte < first_non_ascii)
  {
    throw error(here(), "unexpected character " + quoted({cursor_, 1}));
  }

  constexpr std::string_view hex_digits  = "0123456789ABCDEF";
  constexpr unsigned         nibble_bits = 4;
  constexpr unsigned         nibble_mask = 0xF;
  std::string                message     = "unexpected byte 0x";
  message += hex_digits[byte >> nibble_bits];
  message += hex_digits[byte & nibble_mask];
  message += "; text outside of a string is ASCII";
  throw error(here(), message);
}

void reader::warn(position where, std::string_view message) const
{
  if (warn_)
  {
    warn_({.where_ = where, .message_ = std::string(message)});
  }
}

void reader::skip_blanks() noexcept
{
  while (cursor_ != end_ && is(*cursor_, class_blank))
  {
    ++cursor_;
  }
}

auto reader::skip_gap() -> gap
{
  gap between;
  for (;;)
  {
    skip_blanks();
    if (cursor_ == end_)
    {
      return between;
    }
    switch (*cursor_)
    {
    case '\n':
      ++cursor_;
      ++line_;
      line_start_        = cursor_;
      between.separates_ = true;
      break;
    case ',':
      if (!between.has_comma_)
      {
        between.has_comma_ = true;
        between.comma_     = here();
      }
      between.separates_ = true;
      ++cursor_;
      break;
    case '/':
    {
      if (end_ - cursor_ < 2 || cursor_[1] != '/')
      {
        fail_character();
      }
      auto const* line_end = std::memchr(cursor_, '\n', static_cast<std::size_t>(end_ - cursor_));
      cursor_              = line_end != nullptr ? static_cast<char const*>(line_end) : end_;
      break;
    }
    default:
      return between;
    }
  }
}

void reader::check_gap(gap const& between, bool has_items) const
{
  if (!has_items && between.has_comma_)
  {
    throw error(between.comma_, "unexpected ',' before the first item");
  }
  if (has_items && !between.separates_ && cursor_ != end_ && *cursor_ != '}' && *cursor_ != ']')
  {
    throw error(here(), "expected ',' or a new line before the next item");
  }
}

auto reader::scan_word() noexcept -> std::string_view
{
  auto const* start = cursor_;
  while (cursor_ != end_ && is(*cursor_, class_letter | class_digit))
  {
    ++cursor_;
  }
  return {start, static_cast<std::size_t>(cursor_ - start)};
}

auto reader::scan_string(bool& has_escapes) -> std::string_view
{
  auto const* start = ++cursor_;
  has_escapes       = false;
  for (;;)
  {
    while (cursor_ != end_ && !is(*cursor_, class_string_stop))
    {
      ++cursor_;
    }
    if (cursor_ == end_ || *cursor_ == '\n' || *cursor_ == '\r')
    {
      throw error(position_of(start - 1), "the string has no closing quote on its line");
    }
    if (*cursor_ == '"')
    {
      return {start, static_cast<std::size_t>(cursor_++ - start)};
    }
    if (*cursor_ != '\\')
    {
      throw error(here(), "a control character in a string is written as an escape");
    }
    has_escapes = true;
    // The byte behind a backslash cannot end the string, unless it ends the line
    ++cursor_;
    if (cursor_ != end_ && *cursor_ != '\n' && *cursor_ != '\r')
    {
      ++cursor_;
    }
  }
}

auto reader::scan_code_unit(char const* escape, char const* end) const -> std::uint32_t
{
  constexpr std::ptrdiff_t digit_count = 4;

  auto const*   digits = escape + 2;
  std::uint32_t code   = 0;
  if (end - digits < digit_count || !std::all_of(
                                     digits, digits + digit_count,
                                     [](char c) -> bool
                                     {
                                       return is(c, class_hex);
                                     }))
  {
    throw error(position_of(escape), R"(\u needs four hexadecimal digits)");
  }
  std::from_chars(digits, digits + digit_count, code, hex_base);
  return code;
}

auto reader::decode(std::string_view raw, std::string& buffer) const -> std::string_view
{
  constexpr std::uint32_t high_first  = 0xD800;
  constexpr std::uint32_t low_first   = 0xDC00;
  constexpr std::uint32_t low_last    = 0xDFFF;
  constexpr std::uint32_t pair_offset = 0x10000;
  constexpr std::uint32_t pair_bits   = 10;
  constexpr int           unit_size   = 6;

  buffer.clear();
  auto const* at  = raw.data();
  auto const* end = at + raw.size();
  while (at != end)
  {
    auto const* escape = std::find(at, end, '\\');
    buffer.append(at, escape);
    if (escape == end)
    {
      break;
    }
    at = escape + 2;
    switch (escape[1])
    {
    case 'n':
      buffer += '\n';
      break;
    case 't':
      buffer += '\t';
      break;
    case '"':
    case '\\':
      buffer += escape[1];
      break;
    case 'u':
    {
      auto code = scan_code_unit(escape, end);
      at        = escape + unit_size;
      if (code >= high_first && code <= low_last)
      {
        bool const    has_low = code < low_first && end - at >= 2 && at[0] == '\\' && at[1] == 'u';
        std::uint32_t low     = has_low ? scan_code_unit(at, end) : 0;
        if (low < low_first || low > low_last)
        {
          throw error(position_of(escape), R"(\u with half of a surrogate pair)");
        }
        code = pair_offset + ((code - high_first) << pair_bits) + (low - low_first);
        at += unit_size;
      }
      append_utf8(buffer, code);
      break;
    }
    default:
      throw error(position_of(escape), R"(unknown escape; a string has \n, \t, \", \\ and \uXXXX)");
    }
  }
  return buffer;
}

void reader::scan_digits(char const*& at) const
{
  if (at == end_ || !is(*at, class_digit))
  {
    throw error(position_of(at), "expected a digit");
  }
  while (at != end_ && is(*at, class_digit))
  {
    ++at;
  }
}

void reader::scan_decimal(char const*& at) const
{
  auto const* start = at;
  scan_digits(at);
  if (*start == '0' && at - start > 1)
  {
    throw error(position_of(start), "a number has no leading zeros");
  }
  if (at != end_ && *at == '.')
  {
    ++at;
    scan_digits(at);
  }
  if (at != end_ && (*at == 'e' || *at == 'E'))
  {
    ++at;
    if (at != end_ && (*at == '+' || *at == '-'))
    {
      ++at;
    }
    scan_digits(at);
  }
}

auto reader::scan_number() -> std::string_view
{
  auto const* start = cursor_;
  auto const* at    = cursor_;
  auto const  left  = [&]() -> std::string_view
  {
    return {at, static_cast<std::size_t>(end_ - at)};
  };

  if (*at == '-')
  {
    ++at;
  }
  if (at != start && left().starts_with("inf"))
  {
    at += std::string_view("inf").size();
  }
  else if (at == start && left().starts_with("0x"))
  {
    at += 2;
    auto const* digits = at;
    while (at != end_ && is(*at, class_hex))
    {
      ++at;
    }
    if (at == digits)
    {
      throw error(position_of(at), "expected a hexadecimal digit");
    }
  }
  else
  {
    scan_decimal(at);
  }
  if (at != end_ && (is(*at, class_letter | class_digit) || *at == '.'))
  {
    throw error(position_of(start), "malformed number");
  }
  cursor_ = at;
  return {start, static_cast<std::size_t>(at - start)};
}

auto reader::find_declaration(std::string_view name) const noexcept -> std::uint32_t
{
  for (std::size_t i = 0; i < declarations_.size(); ++i)
  {
    if (declarations_[i].name_ == name)
    {
      return static_cast<std::uint32_t>(i);
    }
  }
  return no_declaration;
}

auto reader::read_declaration() -> bool
{
  constexpr std::string_view keyword = "struct";

  auto const* start = cursor_;
  if (scan_word() != keyword)
  {
    cursor_ = start;
    return false;
  }
  skip_blanks();
  if (cursor_ == end_ || !is(*cursor_, class_letter))
  {
    cursor_ = start; // a field named struct
    return false;
  }

  auto const  where = here();
  declaration decl;
  decl.name_        = scan_word();
  decl.first_field_ = static_cast<std::uint32_t>(declared_fields_.size());
  if (!is_identifier(decl.name_))
  {
    throw error(where, quoted(decl.name_) + " is reserved and cannot name a struct");
  }
  if (find_declaration(decl.name_) != no_declaration)
  {
    throw error(where, "struct " + quoted(decl.name_) + " is declared twice");
  }
  skip_blanks();
  if (!next_is('{'))
  {
    throw error(here(), "expected '{' behind the name of the struct");
  }
  auto const opened = here();
  ++cursor_;
  read_declared_names(decl, opened);
  declarations_.push_back(decl);
  return true;
}

void reader::read_declared_names(declaration& decl, position opened)
{
  for (;;)
  {
    auto const between = skip_gap();
    check_gap(between, decl.field_count_ != 0);
    if (cursor_ == end_)
    {
      throw error(opened, "'{' is never closed");
    }
    auto const where = here();
    if (*cursor_ == '}')
    {
      if (decl.field_count_ == 0)
      {
        throw error(where, "a struct names at least one field");
      }
      ++cursor_;
      return;
    }
    if (!is(*cursor_, class_letter))
    {
      throw error(where, "expected the name of a field, without quotes");
    }
    auto const name = scan_word();
    if (!is_identifier(name))
    {
      throw error(where, quoted(name) + " is reserved and cannot name a field here");
    }
    auto const first = declared_fields_.begin() + static_cast<std::ptrdiff_t>(decl.first_field_);
    if (std::any_of(first, declared_fields_.end(),
                    [name](declared_field const& other) -> bool
                    {
                      return other.name_ == name;
                    }))
    {
      throw error(where, "field " + quoted(name) + " is declared twice");
    }
    if (decl.field_count_ == max_declared_fields)
    {
      throw error(where, "a struct names at most " + std::to_string(max_declared_fields) + " fields");
    }
    declared_fields_.push_back({.name_ = name, .where_ = where});
    ++decl.field_count_;
  }
}

auto reader::next() -> event const&
{
  if (event_.type_ == event_type::end_of_document)
  {
    return event_;
  }

  event_.key_           = {};
  event_.text_          = {};
  event_.key_in_place_  = true;
  event_.text_in_place_ = true;
  event_.slot_          = event::no_slot;
  for (;;)
  {
    frame&     parent  = frames_[depth_];
    auto const between = skip_gap();
    check_gap(between, parent.has_items_);
    event_.where_     = here();
    event_.key_where_ = event_.where_;
    if (cursor_ == end_)
    {
      end_document();
      return event_;
    }
    if (*cursor_ == '}' || *cursor_ == ']')
    {
      close();
      return event_;
    }
    parent.has_items_ = true;
    if (depth_ != 0 || !is(*cursor_, class_letter) || !read_declaration())
    {
      read_item();
      return event_;
    }
  }
}

void reader::read_item()
{
  if (*cursor_ == '"')
  {
    bool       has_escapes = false;
    auto const raw         = scan_string(has_escapes);
    skip_blanks();
    if (next_is('='))
    {
      event_.key_in_place_ = !has_escapes;
      read_key(has_escapes ? decode(raw, key_buffer_) : raw);
      return;
    }
    take_slot();
    set_string(raw, has_escapes);
    return;
  }
  if (is(*cursor_, class_letter))
  {
    auto const word = scan_word();
    skip_blanks();
    if (next_is('='))
    {
      if (!is_identifier(word))
      {
        fail(quoted(word) + " is reserved; as a key it needs quotes");
      }
      read_key(word);
      return;
    }
    take_slot();
    set_word(word);
    return;
  }
  if (*cursor_ != '{' && *cursor_ != '[' && *cursor_ != '-' && !is(*cursor_, class_digit))
  {
    fail_character();
  }
  take_slot();
  read_value();
}

void reader::read_key(std::string_view key)
{
  frame& parent = frames_[depth_];
  if (parent.is_array_)
  {
    fail("an array holds values, not 'name = value'");
  }
  parent.has_named_ = true;
  event_.key_       = key;
  ++cursor_;

  auto const between = skip_gap();
  event_.where_      = here();
  if (between.has_comma_ || cursor_ == end_ || *cursor_ == '}' || *cursor_ == ']')
  {
    throw error(between.has_comma_ ? between.comma_ : here(), "expected a value behind '='");
  }
  read_value();
}

void reader::read_value()
{
  char const c = *cursor_;
  if (c == '"')
  {
    bool       has_escapes = false;
    auto const raw         = scan_string(has_escapes);
    set_string(raw, has_escapes);
  }
  else if (is(c, class_letter))
  {
    auto const word = scan_word();
    skip_blanks();
    set_word(word);
  }
  else if (c == '-' || is(c, class_digit))
  {
    event_.type_ = event_type::number;
    event_.text_ = scan_number();
  }
  else if (c == '{')
  {
    open(event_type::begin_object, {});
  }
  else if (c == '[')
  {
    open(event_type::begin_array, {});
  }
  else
  {
    fail_character();
  }
}

void reader::set_string(std::string_view raw, bool has_escapes)
{
  event_.type_          = event_type::string;
  event_.text_in_place_ = !has_escapes;
  event_.text_          = has_escapes ? decode(raw, text_buffer_) : raw;
}

void reader::set_word(std::string_view word)
{
  bool const is_name = is_identifier(word);
  if (next_is('{'))
  {
    if (!is_name)
    {
      fail(quoted(word) + " is reserved and cannot be a tag");
    }
    open(event_type::begin_object, word);
    return;
  }

  event_.text_ = word;
  if (is_name)
  {
    event_.type_ = event_type::word;
  }
  else if (word == "null")
  {
    event_.type_ = event_type::null;
  }
  else if (word == "true" || word == "false")
  {
    event_.type_ = event_type::boolean;
  }
  else
  {
    event_.type_ = event_type::number;
  }
}

void reader::take_slot()
{
  frame& parent = frames_[depth_];
  if (parent.is_array_)
  {
    return;
  }
  if (depth_ == 0)
  {
    fail("expected 'name = value' or a struct line");
  }
  if (parent.has_named_)
  {
    fail("a value without a name must come before the named ones");
  }
  if (parent.declaration_ == no_declaration)
  {
    fail(parent.tag_.empty() ? std::string("a value without a name needs a tag before the '{'")
                             : "a value without a name needs a struct " + quoted(parent.tag_) + " declared above");
  }
  auto const& decl = declarations_[parent.declaration_];
  if (parent.positional_ == decl.field_count_)
  {
    fail("too many values: struct " + quoted(decl.name_) + " has " + std::to_string(decl.field_count_));
  }
  slot_declaration_ = parent.declaration_;
  event_.slot_      = parent.positional_++;
  event_.key_       = declared_fields_[decl.first_field_ + event_.slot_].name_;
}

void reader::open(event_type type, std::string_view tag)
{
  if (depth_ == max_depth)
  {
    fail("nested deeper than " + std::to_string(max_depth) + " levels");
  }
  event_.type_ = type;
  event_.text_ = tag;

  frame& opened = frames_[++depth_];
  opened        = {.tag_ = tag, .where_ = here(), .is_array_ = type == event_type::begin_array};
  if (!tag.empty())
  {
    opened.declaration_ = find_declaration(tag);
  }
  ++cursor_;
}

void reader::close()
{
  frame const& closed = frames_[depth_];
  bool const   array  = *cursor_ == ']';
  if (depth_ == 0)
  {
    fail_character();
  }
  if (closed.is_array_ != array)
  {
    std::string message = "expected ";
    message += closed.is_array_ ? "']' for the '['" : "'}' for the '{'";
    message += " of line " + std::to_string(closed.where_.line_);
    message += ", found ";
    message += quoted({cursor_, 1});
    fail(message);
  }
  event_.type_ = array ? event_type::end_array : event_type::end_object;
  --depth_;
  ++cursor_;
}

void reader::end_document()
{
  if (depth_ != 0)
  {
    frame const& unclosed = frames_[depth_];
    throw error(unclosed.where_, unclosed.is_array_ ? "'[' is never closed" : "'{' is never closed");
  }
  event_.type_ = event_type::end_of_document;
}

void reader::skip()
{
  if (event_.type_ != event_type::begin_object && event_.type_ != event_type::begin_array)
  {
    return;
  }
  for (std::uint32_t open_count = 1; open_count != 0;)
  {
    switch (next().type_)
    {
    case event_type::begin_object:
    case event_type::begin_array:
      ++open_count;
      break;
    case event_type::end_object:
    case event_type::end_array:
      --open_count;
      break;
    case event_type::end_of_document:
      return;
    case event_type::string:
    case event_type::word:
    case event_type::number:
    case event_type::boolean:
    case event_type::null:
    default:
      break;
    }
  }
}

} // namespace ouly::otn
