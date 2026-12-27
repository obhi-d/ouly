#include "catch2/catch_all.hpp"
#include "ouly/dsl/otn.hpp"
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The reader and writer below the reflection. This file must not include ouly/serializers/otn.hpp.

// NOLINTBEGIN
namespace otn = ouly::otn;
using otn::event_type;

static auto trace(std::string_view text) -> std::string
{
  std::string out;
  otn::reader in(text);
  auto const  item = [&](otn::event const& e, std::string_view value)
  {
    if (!e.key_.empty())
    {
      out += e.key_;
      out += e.slot_ == otn::event::no_slot ? "=" : ":";
    }
    out += value;
    out += ' ';
  };
  for (;;)
  {
    auto const& e = in.next();
    switch (e.type_)
    {
    case event_type::begin_object:
      item(e, std::string(e.text_) + "{");
      break;
    case event_type::begin_array:
      item(e, "[");
      break;
    case event_type::end_object:
      out += "} ";
      break;
    case event_type::end_array:
      out += "] ";
      break;
    case event_type::string:
      item(e, "'" + std::string(e.text_) + "'");
      break;
    case event_type::word:
      item(e, "word(" + std::string(e.text_) + ")");
      break;
    case event_type::number:
    case event_type::boolean:
    case event_type::null:
      item(e, e.text_);
      break;
    case event_type::end_of_document:
      if (!out.empty())
      {
        out.pop_back();
      }
      return out;
    }
  }
}

struct syntax_failure
{
  std::uint32_t line_   = 0;
  std::uint32_t column_ = 0;
  std::string   what_;
};

static auto fail(std::string_view text) -> syntax_failure
{
  try
  {
    trace(text);
  }
  catch (otn::error const& e)
  {
    return {e.where().line_, e.where().column_, e.what()};
  }
  return {};
}

#define REQUIRE_FAILS(text, line, column, message)                                                                     \
  do                                                                                                                   \
  {                                                                                                                    \
    auto const failed = fail(text);                                                                                    \
    CAPTURE(std::string_view(text), failed.what_);                                                                     \
    CHECK(failed.line_ == line);                                                                                       \
    CHECK(failed.column_ == column);                                                                                   \
    CHECK_THAT(failed.what_, Catch::Matchers::ContainsSubstring(message));                                             \
  }                                                                                                                    \
  while (false)

TEST_CASE("otn reader: events", "[otn]")
{
  CHECK(trace("") == "");
  CHECK(trace(" \n// only a comment") == "");
  CHECK(trace(R"(
// comment
struct Node { id, type, pos, params }

version = 1
nodes = [
  Node { 1, level_curve, [0, 0] }   // trailing comment
  Node { 2, resample_path, [320, 0], { Spacing = 2.5, "Start Offset" = 0 } }
]
)") == "version=1 nodes=[ Node{ id:1 type:word(level_curve) pos:[ 0 0 ] } "
       "Node{ id:2 type:word(resample_path) pos:[ 320 0 ] params:{ Spacing=2.5 Start Offset=0 } } ]");

  // Mixed, and a tag without a struct line while all items are named
  CHECK(trace("struct P { x, y }, a = P { 1, y = 2 }, b = Q { z = 3 }, c = P {}") ==
        "a=P{ x:1 y=2 } b=Q{ z=3 } c=P{ }");
  // struct is a keyword only in front of a name
  CHECK(trace("struct = 1\n\"struct\" = 2, a = struct") == "struct=1 struct=2 a=word(struct)");
}

TEST_CASE("otn reader: separators and newlines", "[otn]")
{
  for (auto const* text :
       {"a=1,b=[1,2],c={d=3}", "a = 1\nb = [1 , 2]\nc = { d = 3 }", "a = 1,,\n,b = [1,,2,],c = {d=3,},",
        "a =\n 1\r\nb = // why\n\n [\r\n1\r\n2\n\n]\r\nc = {\n\nd = 3\n}\r\n",
        "\xEF\xBB\xBF"
        "a = 1\nb = [ // one\n 1\n // two\n 2 ]\nc\t=\t{ d = 3 }"})
  {
    CAPTURE(text);
    CHECK(trace(text) == "a=1 b=[ 1 2 ] c={ d=3 }");
  }
  // A tag is on the line of its bracket
  CHECK(trace("a = [T\n{}]") == "a=[ word(T) { } ]");

  REQUIRE_FAILS("a = 1 b = 2", 1, 7, "expected ',' or a new line");
  REQUIRE_FAILS("a = [1 2]", 1, 8, "expected ',' or a new line");
  REQUIRE_FAILS("a = [, 1]", 1, 6, "unexpected ','");
  REQUIRE_FAILS("a = [\n,]", 2, 1, "unexpected ','");
  REQUIRE_FAILS(", a = 1", 1, 1, "unexpected ','");
  REQUIRE_FAILS("a\n= 1", 1, 1, "expected 'name = value'");
  REQUIRE_FAILS("a = , 1", 1, 5, "expected a value");
  REQUIRE_FAILS("a =", 1, 4, "expected a value");
  REQUIRE_FAILS("b = { a = }", 1, 11, "expected a value");
}

TEST_CASE("otn reader: strings", "[otn]")
{
  CHECK(trace(R"(a = "", "b c" = "\n\t\"\\", d = "// no comment")") == "a='' b c='\n\t\"\\' d='// no comment'");
  CHECK(trace(R"(a = "\u0041\u00e9\u20AC\uD83D\uDE00", "k\u0021" = 1)") ==
        "a='A\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80' k!=1");
  CHECK(trace("a = \"\xC3\xA9\"") == "a='\xC3\xA9'");

  otn::reader in(R"(plain = "text", "escaped\n" = "\u0000")");
  in.next();
  CHECK(in.current().key_in_place_);
  CHECK(in.current().text_in_place_);
  in.next();
  CHECK(in.current().key_ == "escaped\n");
  CHECK_FALSE(in.current().key_in_place_);
  CHECK(in.current().text_ == std::string_view("\0", 1));
  CHECK_FALSE(in.current().text_in_place_);

  REQUIRE_FAILS("a = \"b", 1, 5, "closing quote");
  REQUIRE_FAILS("a = \"b\nc\"", 1, 5, "closing quote");
  REQUIRE_FAILS("a = \"b\\\nc\"", 1, 5, "closing quote");
  REQUIRE_FAILS("a = \"b\tc\"", 1, 7, "control character");
  REQUIRE_FAILS(R"(a = "b\x")", 1, 7, "unknown escape");
  REQUIRE_FAILS(R"(a = "\u12g4")", 1, 6, "four hexadecimal digits");
  REQUIRE_FAILS(R"(a = "\u12")", 1, 6, "four hexadecimal digits");
  REQUIRE_FAILS(R"(a = "\uD83D")", 1, 6, "surrogate");
  REQUIRE_FAILS(R"(a = "\uD83Dx\uDE00")", 1, 6, "surrogate");
  REQUIRE_FAILS(R"(a = "\uDE00\uD83D")", 1, 6, "surrogate");
}

TEST_CASE("otn reader: numbers and reserved words", "[otn]")
{
  CHECK(
   trace("a = [0, -0, 12, -7, 1.5, -0.25, 1e3, 1.5E-7, 2e+10, 0x1F, 0xffffFFFF, inf, -inf, nan, true, false, null]") ==
   "a=[ 0 -0 12 -7 1.5 -0.25 1e3 1.5E-7 2e+10 0x1F 0xffffFFFF inf -inf nan true false null ]");

  for (auto const* bad : {"01", "00", "-01", "1.", "1.e3", "-", "1e", "1e+", "0x", "0xG", "-0x1", "12ab", "1.2.3",
                          "0X1F", "-nan", "-info", "1_000", "+1", ".5"})
  {
    CAPTURE(bad);
    CHECK(fail("a = " + std::string(bad)).line_ == 1);
  }

  std::int8_t   small      = 5;
  std::uint64_t large      = 0;
  std::int64_t  lowest     = 0;
  std::uint32_t unsigned32 = 0;
  float         real       = 0;
  double        precise    = 0;
  CHECK(otn::to_number("-128", small));
  CHECK(small == -128);
  CHECK_FALSE(otn::to_number("128", small));
  CHECK_FALSE(otn::to_number("1.0", small));
  CHECK_FALSE(otn::to_number("nan", small));
  CHECK(small == -128);
  CHECK(otn::to_number("18446744073709551615", large));
  CHECK(large == std::numeric_limits<std::uint64_t>::max());
  CHECK_FALSE(otn::to_number("18446744073709551616", large));
  CHECK_FALSE(otn::to_number("-1", large));
  CHECK(otn::to_number("-9223372036854775808", lowest));
  CHECK(lowest == std::numeric_limits<std::int64_t>::min());
  CHECK(otn::to_number("0xFFFFFFFF", unsigned32));
  CHECK(unsigned32 == 0xFFFFFFFFU);
  CHECK(otn::to_number("0x10", real));
  CHECK(real == 16.0F);
  CHECK(otn::to_number("-inf", real));
  CHECK(real == -std::numeric_limits<float>::infinity());
  CHECK(otn::to_number("nan", precise));
  CHECK(std::isnan(precise));
  CHECK_FALSE(otn::to_number("1e999", precise));

  REQUIRE_FAILS("true = 1", 1, 1, "'true' is reserved");
  REQUIRE_FAILS("a = null {}", 1, 5, "'null' is reserved");
  REQUIRE_FAILS("struct inf { a }", 1, 8, "'inf' is reserved");
}

TEST_CASE("otn reader: structs and values by position", "[otn]")
{
  REQUIRE_FAILS("a = { 1 }", 1, 7, "needs a tag");
  REQUIRE_FAILS("a = T { 1 }", 1, 9, "needs a struct 'T'");
  REQUIRE_FAILS("a = T { 1 }\nstruct T { x }", 1, 9, "needs a struct 'T'");
  REQUIRE_FAILS("struct T { x, y }\na = T {\n 1, 2,\n  3 }", 4, 3, "too many values: struct 'T' has 2");
  REQUIRE_FAILS("struct T { x, y }\na = T { x = 1, 2 }", 2, 16, "must come before the named ones");
  REQUIRE_FAILS("struct T { x }\nstruct T { y }", 2, 8, "declared twice");
  REQUIRE_FAILS("struct T { x\n x }", 2, 2, "field 'x' is declared twice");
  REQUIRE_FAILS("struct T {}", 1, 11, "at least one field");
  REQUIRE_FAILS("struct T\n{ x }", 1, 9, "expected '{'");
  REQUIRE_FAILS("struct T { \"x\" }", 1, 12, "without quotes");
  REQUIRE_FAILS("struct T { x y }", 1, 14, "expected ',' or a new line");
  REQUIRE_FAILS("struct T { x", 1, 10, "never closed");
  REQUIRE_FAILS("a = 1\n5", 2, 1, "expected 'name = value'");
  REQUIRE_FAILS("a = [b = 1]", 1, 6, "an array holds values");

  std::string fields = "f0";
  for (std::uint32_t i = 1; i < otn::max_declared_fields; ++i)
  {
    fields += ",f" + std::to_string(i);
  }
  CHECK(fail("struct T { " + fields + " }").line_ == 0);
  CHECK(fail("struct T { " + fields + ", more }").what_.find("at most 256") != std::string::npos);
}

TEST_CASE("otn reader: malformed documents", "[otn]")
{
  REQUIRE_FAILS("a = [1, 2\nb = 3", 2, 1, "an array holds values");
  REQUIRE_FAILS("a = [\n [1, 2\n", 2, 2, "'[' is never closed");
  REQUIRE_FAILS("a = {\n  b = 1\n]", 3, 1, "expected '}' for the '{' of line 1");
  REQUIRE_FAILS("a = 1\n}", 2, 1, "unexpected character '}'");
  REQUIRE_FAILS("a = @", 1, 5, "unexpected character '@'");
  REQUIRE_FAILS("a = 1 / 2", 1, 7, "unexpected character '/'");
  REQUIRE_FAILS("a = \xC3\xA9", 1, 5, "unexpected byte 0xC3");
  REQUIRE_FAILS(std::string_view("a = \0", 5), 1, 5, "unexpected byte 0x00");

  auto const nested = [](std::uint32_t depth)
  {
    return "a = " + std::string(depth, '[') + std::string(depth, ']');
  };
  CHECK(fail(nested(otn::max_depth)).line_ == 0);
  CHECK(fail(nested(otn::max_depth + 1)).what_.find("nested deeper than 128") != std::string::npos);
  CHECK(fail("a = " + std::string(100000, '[')).what_.find("nested deeper than 128") != std::string::npos);
}

TEST_CASE("otn reader: positions, skipping and the end", "[otn]")
{
  otn::reader in("struct T { x }\nfirst = {\n  a = [1, { b = \"]\" }]\n}, second =\n  T { 5 }\n");
  CHECK(in.current().type_ == event_type::begin_object);

  in.next();
  CHECK(in.current().key_ == "first");
  CHECK(in.current().key_where_ == otn::position{2, 1});
  CHECK(in.current().where_ == otn::position{2, 9});
  in.skip();
  CHECK(in.current().type_ == event_type::end_object);
  CHECK(in.current().where_ == otn::position{4, 1});

  REQUIRE(in.next_item());
  CHECK(in.current().key_ == "second");
  CHECK(in.current().key_where_ == otn::position{4, 4});
  CHECK(in.current().where_ == otn::position{5, 3});
  REQUIRE(in.next_item());
  CHECK(in.current().key_ == "x");
  CHECK(in.current().slot_ == 0);
  CHECK(in.current().where_ == otn::position{5, 7});
  in.skip();
  CHECK_FALSE(in.next_item());

  CHECK_FALSE(in.next_item());
  CHECK(in.current().type_ == event_type::end_of_document);
  CHECK(in.next().type_ == event_type::end_of_document);
}

TEST_CASE("otn writer: values and keys", "[otn]")
{
  otn::writer out;
  out.key("plain");
  out.string("a\"b\\c\n\t\r\x01\xC3\xA9");
  out.key("two words");
  out.word("idle");
  out.key("null");
  out.word("nan");
  out.key("struct");
  out.boolean(true);
  out.key("n");
  out.begin_array();
  out.number(-5);
  out.number(std::numeric_limits<std::uint64_t>::max());
  out.number(0.1F);
  out.number(0.1);
  out.number(-0.0);
  out.number(100000.0F);
  out.number(1e20);
  out.number(1e-7);
  out.number(-std::numeric_limits<double>::infinity());
  out.number(-std::numeric_limits<float>::quiet_NaN());
  out.null();
  out.end_array();
  out.key("empty");
  out.begin_object("T");
  out.end_object();

  auto const text = out.str();
  CHECK(text == "plain = \"a\\\"b\\\\c\\n\\t\\u000D\\u0001\xC3\xA9\"\n"
                "\"two words\" = idle\n"
                "\"null\" = \"nan\"\n"
                "struct = true\n"
                "n = [-5, 18446744073709551615, 0.1, 0.1, -0, 100000, 1e+20, 1e-07, -inf, nan, null]\n"
                "empty = T {}\n");
  CHECK(fail(text).line_ == 0);
}

TEST_CASE("otn writer: declarations", "[otn]")
{
  otn::writer                         out;
  std::vector<std::string_view> const fields{"x", "y"};
  std::vector<std::string_view> const other{"x", "z"};
  std::vector<std::string_view> const unfit{"x", "two words"};
  CHECK(out.declare("P", fields));
  CHECK(out.declare("P", fields));
  CHECK_FALSE(out.declare("P", other));
  CHECK_FALSE(out.declare("Q", unfit));
  CHECK_FALSE(out.declare("true", fields));
  out.key("a");
  out.begin_object("P");
  out.number(1);
  out.key("y");
  out.number(2);
  out.end_object();
  CHECK(out.str() == "struct P { x, y }\n\na = P { 1, y = 2 }\n");
  CHECK_THROWS(out.begin_object("not a tag"));
}

TEST_CASE("otn writer: layout", "[otn]")
{
  auto const objects = [](otn::writer& out, int count, int width)
  {
    out.begin_array();
    for (int i = 0; i < count; ++i)
    {
      out.begin_object();
      out.key("text");
      out.string(std::string(static_cast<std::size_t>(width), 'x'));
      out.key("at");
      out.begin_array();
      out.number(i);
      out.number(2);
      out.end_array();
      out.end_object();
    }
    out.end_array();
  };

  {
    // An object per line, and all containers around them open too
    otn::writer out;
    out.key("a");
    out.begin_object();
    out.key("b");
    objects(out, 2, 3);
    out.key("c");
    out.number(1);
    out.end_object();
    CHECK(out.str() == "a = {\n  b = [\n    { text = \"xxx\", at = [0, 2] }\n    { text = \"xxx\", at = [1, 2] }\n  ]\n"
                       "  c = 1\n}\n");
  }
  {
    // Too long for a line
    otn::writer out;
    out.key("a");
    objects(out, 1, 110);
    CHECK(out.str() == "a = [\n  {\n    text = \"" + std::string(110, 'x') + "\"\n    at = [0, 2]\n  }\n]\n");
  }
  {
    // Rows of numbers: each row on a line, once they do not fit together
    otn::writer out;
    out.key("rows");
    out.begin_array();
    for (int row = 0; row < 3; ++row)
    {
      out.begin_array();
      for (int i = 0; i < 14; ++i)
      {
        out.number(100 + i);
      }
      out.end_array();
    }
    out.end_array();
    std::string const line = "[100, 101, 102, 103, 104, 105, 106, 107, 108, 109, 110, 111, 112, 113]\n";
    CHECK(out.str() == "rows = [\n  " + line + "  " + line + "  " + line + "]\n");
  }
  {
    // Every width around the limit reads back as the same events, and no line of small items is too long
    for (int count = 0; count < 90; ++count)
    {
      otn::writer out;
      std::string expected = "a={ b=[ ";
      out.key("a");
      out.begin_object();
      out.key("b");
      out.begin_array();
      for (int i = 0; i < count; ++i)
      {
        out.number(i);
        expected += std::to_string(i) + " ";
      }
      out.end_array();
      out.key("c");
      out.begin_array();
      out.begin_array();
      out.number(count);
      out.end_array();
      out.word("w");
      out.end_array();
      out.end_object();
      expected += "] c=[ [ " + std::to_string(count) + " ] word(w) ] }";

      auto const text = out.str();
      CAPTURE(text);
      REQUIRE(trace(text) == expected);
      std::size_t start = 0;
      for (auto end = text.find('\n'); end != std::string::npos; start = end + 1, end = text.find('\n', start))
      {
        REQUIRE(end - start <= 120);
      }
    }
  }

  otn::writer deep;
  deep.key("a");
  for (std::uint32_t i = 0; i < otn::max_depth; ++i)
  {
    deep.begin_array();
  }
  CHECK_THROWS_AS(deep.begin_array(), std::runtime_error);
}
// NOLINTEND
