// SPDX-License-Identifier: MIT

#include "ouly/dsl/otn.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

namespace ouly::otn
{

namespace
{

constexpr std::size_t max_line_width = 120;
constexpr std::size_t indent_width   = 2;

constexpr std::string_view separator = ", ";

// Outside of this range a float is written with an exponent
constexpr double fixed_first = 1e-5;
constexpr double fixed_last  = 1e15;

// Holds the shortest form of any double and any 64 bit integer
constexpr std::size_t number_size = 64;

using number_buffer = std::array<char, number_size>;

template <std::floating_point T>
auto format_float(number_buffer& buffer, T value) -> std::string_view
{
  if (std::isnan(value))
  {
    return "nan";
  }
  if (std::isinf(value))
  {
    return value < 0 ? "-inf" : "inf";
  }
  auto const magnitude   = std::abs(static_cast<double>(value));
  auto const format      = magnitude == 0 || (magnitude >= fixed_first && magnitude < fixed_last)
                            ? std::chars_format::fixed
                            : std::chars_format::scientific;
  auto const [ptr, code] = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value, format);
  if (code != std::errc{})
  {
    throw std::runtime_error("otn: a number does not fit its buffer");
  }
  return {buffer.data(), ptr};
}

template <std::integral T>
auto format_integer(number_buffer& buffer, T value) -> std::string_view
{
  return {buffer.data(), std::to_chars(buffer.data(), buffer.data() + buffer.size(), value).ptr};
}

} // namespace

writer::writer() : frames_(1) {}

writer::~writer() noexcept = default;

auto writer::declare(std::string_view name, std::span<std::string_view const> fields) -> bool
{
  auto const known = std::ranges::find(declarations_, name, &declaration::name_);
  if (known != declarations_.end())
  {
    return std::ranges::equal(known->fields_, fields);
  }
  if (fields.empty() || fields.size() > max_declared_fields || !is_identifier(name) ||
      !std::ranges::all_of(fields, is_identifier))
  {
    return false;
  }

  std::string line = "struct ";
  line += name;
  line += " { ";
  std::size_t line_start = 0;
  bool        first      = true;
  for (auto const field : fields)
  {
    if (!first)
    {
      if (line.size() - line_start + separator.size() + field.size() + 2U > max_line_width)
      {
        line += '\n';
        line_start = line.size();
        line.append(indent_width, ' ');
      }
      else
      {
        line += separator;
      }
    }
    line += field;
    first = false;
  }
  line += " }\n";
  declaration_lines_ += line;
  declarations_.push_back({
   .name_ = std::string(name), .fields_ = {fields.begin(), fields.end()}
  });
  return true;
}

void writer::begin_object(std::string_view tag)
{
  begin_item(item::object);
  if (!tag.empty())
  {
    if (!is_identifier(tag))
    {
      throw std::invalid_argument("otn: '" + std::string(tag) + "' cannot be a tag");
    }
    text_ += tag;
    text_ += ' ';
  }
  open('{');
}

void writer::end_object()
{
  close(" }");
}

void writer::begin_array()
{
  begin_item(item::array);
  open('[');
  frames_.back().is_array_ = true;
  frames_.back().packed_   = true;
}

void writer::end_array()
{
  close("]");
}

void writer::key(std::string_view name)
{
  OULY_ASSERT(!frames_.back().is_array_ && !after_key_);
  begin_item(item::scalar);
  if (is_identifier(name))
  {
    text_ += name;
  }
  else
  {
    quote(name);
  }
  text_ += " = ";
  after_key_ = true;
}

void writer::string(std::string_view text)
{
  begin_item(item::scalar);
  quote(text);
  fit(0);
}

void writer::word(std::string_view name)
{
  if (is_identifier(name))
  {
    scalar(name);
  }
  else
  {
    string(name);
  }
}

void writer::boolean(bool value)
{
  scalar(value ? "true" : "false");
}

void writer::null()
{
  scalar("null");
}

void writer::number(float value)
{
  number_buffer buffer;
  scalar(format_float(buffer, value));
}

void writer::number(double value)
{
  number_buffer buffer;
  scalar(format_float(buffer, value));
}

void writer::signed_number(std::int64_t value)
{
  number_buffer buffer;
  scalar(format_integer(buffer, value));
}

void writer::unsigned_number(std::uint64_t value)
{
  number_buffer buffer;
  scalar(format_integer(buffer, value));
}

auto writer::str() const -> std::string
{
  OULY_ASSERT(frames_.size() == 1 && !after_key_);
  std::string document = declaration_lines_;
  if (!document.empty() && !text_.empty())
  {
    document += '\n';
  }
  document += text_;
  if (!text_.empty())
  {
    document += '\n';
  }
  return document;
}

void writer::scalar(std::string_view text)
{
  begin_item(item::scalar);
  text_ += text;
  fit(0);
}

void writer::begin_item(item kind)
{
  if (after_key_)
  {
    after_key_ = false;
    return;
  }

  auto const index = frames_.size() - 1U;
  if (frames_.back().is_array_ && kind != item::scalar)
  {
    if (kind == item::object)
    {
      while (broken_ <= index)
      {
        break_outermost();
      }
    }
    frames_.back().packed_ = false;
  }

  frame& parent = frames_.back();
  if (index >= broken_)
  {
    if (parent.has_items_)
    {
      separators_.push_back(text_.size());
      text_ += separator;
    }
    else if (!parent.is_array_)
    {
      text_ += ' ';
    }
  }
  else if (parent.packed_ && parent.has_items_)
  {
    parent.last_separator_ = text_.size();
    text_ += separator;
  }
  else if (index != 0 || parent.has_items_)
  {
    new_line(index);
  }
  parent.has_items_ = true;
}

void writer::open(char bracket)
{
  if (frames_.size() > max_depth)
  {
    throw std::runtime_error("otn: nested deeper than " + std::to_string(max_depth) + " levels");
  }
  text_ += bracket;
  fit(0);
  frames_.push_back({.open_ = text_.size() - 1U, .first_break_ = separators_.size()});
}

void writer::close(std::string_view bracket)
{
  OULY_ASSERT(frames_.size() > 1 && !after_key_);
  if (frames_.back().has_items_)
  {
    fit(bracket.size());
    if (frames_.size() <= broken_)
    {
      new_line(frames_.size() - 2U);
      bracket = bracket.substr(bracket.size() - 1U);
    }
    text_ += bracket;
  }
  else
  {
    text_ += bracket.back();
  }
  separators_.resize(frames_.back().first_break_);
  frames_.pop_back();
  broken_ = std::min(broken_, frames_.size());
  fit(0);
}

void writer::quote(std::string_view text)
{
  constexpr std::string_view hex_digits      = "0123456789ABCDEF";
  constexpr unsigned char    first_printable = 0x20;
  constexpr unsigned         nibble_bits     = 4;
  constexpr unsigned         nibble_mask     = 0xF;

  text_ += '"';
  for (char const c : text)
  {
    auto const byte = static_cast<unsigned char>(c);
    if (c == '"' || c == '\\')
    {
      text_ += '\\';
      text_ += c;
    }
    else if (c == '\n')
    {
      text_ += "\\n";
    }
    else if (c == '\t')
    {
      text_ += "\\t";
    }
    else if (byte < first_printable)
    {
      text_ += "\\u00";
      text_ += hex_digits[byte >> nibble_bits];
      text_ += hex_digits[byte & nibble_mask];
    }
    else
    {
      text_ += c;
    }
  }
  text_ += '"';
}

void writer::new_line(std::size_t indent)
{
  text_ += '\n';
  line_start_ = text_.size();
  text_.append(indent * indent_width, ' ');
}

/** Gives every item of the outermost frame that is still on one line its own line, or in a packed array a new line to
 * all of them. The frames inside it move along with its last item. */
void writer::break_outermost()
{
  auto const index  = broken_++;
  frame&     broken = frames_[index];
  if (!broken.has_items_)
  {
    return;
  }

  auto const first = broken.first_break_;
  auto const last  = index + 1U < frames_.size() ? frames_[index + 1U].first_break_ : separators_.size();
  auto const start = broken.open_ + 1U;
  tail_.assign(text_, start);
  text_.resize(start);

  // Offsets in tail_; an object has a blank behind its bracket
  std::size_t at = broken.is_array_ ? 0U : 1U;
  new_line(index);
  if (!broken.packed_)
  {
    for (auto i = first; i < last; ++i)
    {
      auto const end = separators_[i] - start;
      text_.append(tail_, at, end - at);
      new_line(index);
      at = end + separator.size();
    }
  }
  auto const old_offset = start + at;
  auto const new_offset = text_.size();
  text_.append(tail_, at);

  auto const moved = [&](std::size_t offset) -> std::size_t
  {
    return offset - old_offset + new_offset;
  };
  if (broken.packed_ && last != first)
  {
    broken.last_separator_ = moved(separators_[last - 1U]);
  }
  for (auto i = last; i < separators_.size(); ++i)
  {
    separators_[i - (last - first)] = moved(separators_[i]);
  }
  separators_.resize(separators_.size() - (last - first));
  for (auto i = index + 1U; i < frames_.size(); ++i)
  {
    frames_[i].open_ = moved(frames_[i].open_);
    frames_[i].first_break_ -= last - first;
  }
}

void writer::fit(std::size_t extra)
{
  while (text_.size() - line_start_ + extra > max_line_width)
  {
    if (broken_ < frames_.size())
    {
      break_outermost();
      continue;
    }

    frame& parent = frames_.back();
    if (parent.packed_ && parent.last_separator_ > line_start_)
    {
      tail_.assign(text_, parent.last_separator_ + separator.size());
      text_.resize(parent.last_separator_);
      new_line(frames_.size() - 1U);
      text_ += tail_;
    }
    return;
  }
}

} // namespace ouly::otn
