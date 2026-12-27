#include "catch2/catch_all.hpp"
#include "ouly/containers/small_vector.hpp"
#include "ouly/containers/soavector.hpp"
#include "ouly/serializers/otn.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <deque>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

// NOLINTBEGIN
namespace otn = ouly::otn;

namespace otn_serializer_test
{

enum class plain_enum : std::int8_t
{
  low  = -3,
  high = 7
};

enum class node_kind
{
  level_curve,
  resample,
  odd
};

struct float3
{
  float x = 0, y = 0, z = 0;
  auto  operator==(float3 const&) const -> bool = default;
};

struct node
{
  int                          id   = 0;
  node_kind                    type = node_kind::level_curve;
  std::array<int, 2>           pos{};
  std::map<std::string, float> params;

  auto operator==(node const&) const -> bool = default;
};

class account
{
public:
  static auto reflect() noexcept
  {
    return ouly::bind(ouly::bind<"name", &account::name_>(),
                      ouly::bind<"balance", &account::get_balance, &account::set_balance>(),
                      ouly::bind<"home", &account::get_home, &account::set_home>());
  }

  auto get_balance() const -> int
  {
    return balance_;
  }
  void set_balance(int value)
  {
    balance_ = value;
  }
  auto get_home() const -> float3
  {
    return home_;
  }
  void set_home(float3 value)
  {
    home_ = value;
  }
  auto operator==(account const&) const -> bool = default;

  std::string name_;

private:
  int    balance_ = 0;
  float3 home_{};
};

struct edge
{
  int  from                                  = 0;
  int  to                                    = 0;
  auto operator==(edge const&) const -> bool = default;
};

using shape = std::variant<std::monostate, int, std::string, edge, node>;

} // namespace otn_serializer_test

using namespace otn_serializer_test;

template <>
struct ouly::convert<node_kind>
{
  static auto to_type(node_kind value) -> std::string_view
  {
    return value == node_kind::level_curve ? "level_curve" : value == node_kind::resample ? "resample" : "odd kind";
  }
  static void from_type(node_kind& value, std::string_view text)
  {
    if (text != "level_curve" && text != "resample" && text != "odd kind")
    {
      throw std::invalid_argument("no such node kind");
    }
    value = text == "level_curve" ? node_kind::level_curve : text == "resample" ? node_kind::resample : node_kind::odd;
  }
};

template <>
struct ouly::convert<float3>
{
  static auto to_type(float3 const& value) -> std::array<float, 3>
  {
    return {value.x, value.y, value.z};
  }
  static void from_type(float3& value, std::array<float, 3> const& data)
  {
    value = {data[0], data[1], data[2]};
  }
};

template <>
struct ouly::index_transform<shape>
{
  static constexpr std::array<std::string_view, 5> names{"none", "count", "text", "edge", "node"};

  static auto from_index(std::size_t index) -> std::string_view
  {
    return names[index];
  }
};

template <>
inline constexpr std::string_view ouly::otn::struct_name<node> = "Node";
template <>
inline constexpr std::string_view ouly::otn::struct_name<edge> = "Edge";

namespace otn_serializer_test
{

template <typename T>
auto round_trip(T const& value) -> std::string
{
  auto const text = otn::to_string(value);
  CAPTURE(text);
  T    loaded;
  auto warnings = 0;
  otn::from_string(loaded, text,
                   [&warnings](otn::warning const&)
                   {
                     ++warnings;
                   });
  CHECK(loaded == value);
  CHECK(warnings == 0);
  CHECK(otn::to_string(loaded) == text);
  return text;
}

struct failure
{
  otn::position where_{0, 0};
  std::string   what_;
};

template <typename T>
auto fail(std::string_view text) -> failure
{
  try
  {
    T value;
    otn::from_string(value, text);
  }
  catch (otn::error const& e)
  {
    return {e.where(), e.what()};
  }
  return {};
}

template <typename T>
auto load(std::string_view text) -> T
{
  T value;
  otn::from_string(value, text);
  return value;
}

#define REQUIRE_FAILS(type, text, line, column, message)                                                               \
  do                                                                                                                   \
  {                                                                                                                    \
    auto const failed = fail<type>(text);                                                                              \
    CAPTURE(std::string_view(text), failed.what_);                                                                     \
    CHECK(failed.where_ == otn::position{line, column});                                                               \
    CHECK_THAT(failed.what_, Catch::Matchers::ContainsSubstring(message));                                             \
  }                                                                                                                    \
  while (false)

} // namespace otn_serializer_test

TEST_CASE("otn serializer: scalars", "[otn]")
{
  struct scalars
  {
    bool          yes = false;
    char          c   = 0;
    std::int8_t   i8  = 0;
    std::uint16_t u16 = 0;
    std::int64_t  i64 = 0;
    std::uint64_t u64 = 0;
    float         f   = 0;
    double        d   = 0;
    std::string   text;
    plain_enum    plain                                    = plain_enum::low;
    node_kind     kind                                     = node_kind::level_curve;
    node_kind     odd                                      = node_kind::level_curve;
    auto          operator==(scalars const&) const -> bool = default;
  };
  scalars value{true,
                'x',
                -128,
                65535,
                std::numeric_limits<std::int64_t>::min(),
                std::numeric_limits<std::uint64_t>::max(),
                0.1F,
                0.1,
                "a \"b\"\n// \xC3\xA9",
                plain_enum::high,
                node_kind::resample,
                node_kind::odd};
  CHECK(round_trip(value) == "yes = true\nc = 120\ni8 = -128\nu16 = 65535\ni64 = -9223372036854775808\n"
                             "u64 = 18446744073709551615\nf = 0.1\nd = 0.1\ntext = \"a \\\"b\\\"\\n// \xC3\xA9\"\n"
                             "plain = 7\nkind = resample\nodd = \"odd kind\"\n");

  for (float const f : {std::numeric_limits<float>::max(), std::numeric_limits<float>::denorm_min(), 16777217.0F,
                        1.0F / 3.0F, -1e-5F, 1e15F, std::numeric_limits<float>::infinity()})
  {
    value.f = f;
    value.d = static_cast<double>(f) / 3.0;
    round_trip(value);
  }
  CHECK(std::isnan(load<scalars>("f = nan").f));

  CHECK(load<scalars>("kind = \"resample\"").kind == node_kind::resample);
  REQUIRE_FAILS(scalars, "text = bare", 1, 8, "expected a string, found a name 'bare'; text needs quotes");
  REQUIRE_FAILS(scalars, "text = null", 1, 8, "expected a string, found null");
  REQUIRE_FAILS(scalars, "text = 5", 1, 8, "expected a string, found a number");
  REQUIRE_FAILS(scalars, "yes = 1", 1, 7, "expected true or false, found a number");
  REQUIRE_FAILS(scalars, "kind = 1", 1, 8, "found a number");
  REQUIRE_FAILS(scalars, "kind = other", 1, 8, "no such node kind");
  REQUIRE_FAILS(scalars, "plain = high", 1, 9, "expected a number, found a name 'high'");
  REQUIRE_FAILS(scalars, "i8 =\n 128", 2, 2, "out of range");
  REQUIRE_FAILS(scalars, "u16 = -1", 1, 7, "out of range");
  REQUIRE_FAILS(scalars, "u16 = 1.0", 1, 7, "expected an integer, found 1.0");
  REQUIRE_FAILS(scalars, "f = \"1\"", 1, 5, "expected a number, found a string");
  REQUIRE_FAILS(scalars, "f = 1e60", 1, 5, "out of range");
  REQUIRE_FAILS(scalars, "f = {}", 1, 5, "expected a number, found an object");
}

TEST_CASE("otn serializer: containers", "[otn]")
{
  struct containers
  {
    std::vector<int>                            numbers;
    std::vector<bool>                           flags;
    std::vector<std::vector<std::string>>       nested;
    std::deque<float3>                          points;
    std::array<edge, 2>                         fixed{};
    std::set<int>                               sorted;
    std::unordered_set<int>                     hashed;
    std::map<std::string, edge>                 by_name;
    std::unordered_map<std::string, int>        hashed_by_name;
    std::map<node_kind, int>                    by_kind;
    std::map<int, std::string>                  by_number;
    std::unordered_map<int, int>                hashed_by_number;
    std::pair<int, std::string>                 pair;
    std::tuple<int, float3, std::optional<int>> tuple;
    auto                                        operator==(containers const&) const -> bool = default;
  };
  containers value{
   .numbers          = {1, 2, 3},
   .flags            = {true, false},
   .nested           = {{"a", "b"}, {}, {"c"}},
   .points           = {{1, 2, 3}, {0.5F, 0, 0}},
   .fixed            = {edge{1, 2}, edge{3, 4}},
   .sorted           = {3, 1, 2},
   .hashed           = {9, 4, 100, 7},
   .by_name          = {{"first", {1, 2}}, {"second one", {3, 4}}},
   .hashed_by_name   = {{"b", 2}, {"a", 1}, {"true", 3}},
   .by_kind          = {{node_kind::odd, 1}, {node_kind::resample, 2}},
   .by_number        = {{2, "two"}, {-1, "minus"}},
   .hashed_by_number = {{5, 6}, {1, 2}},
   .pair             = {1, "one"},
   .tuple            = {1, {1, 2, 3}, std::nullopt},
  };
  CHECK(round_trip(value) == R"(struct Edge { from, to }

numbers = [1, 2, 3]
flags = [true, false]
nested = [["a", "b"], [], ["c"]]
points = [[1, 2, 3], [0.5, 0, 0]]
fixed = [
  Edge { 1, 2 }
  Edge { 3, 4 }
]
sorted = [1, 2, 3]
hashed = [4, 7, 9, 100]
by_name = { first = Edge { 1, 2 }, "second one" = Edge { 3, 4 } }
hashed_by_name = { a = 1, b = 2, "true" = 3 }
by_kind = { resample = 2, "odd kind" = 1 }
by_number = [[-1, "minus"], [2, "two"]]
hashed_by_number = [[1, 2], [5, 6]]
pair = [1, "one"]
tuple = [1, [1, 2, 3], null]
)");

  // Containers are replaced; a fixed array and a tuple keep what is not given
  otn::from_string(value, "numbers = [4], by_name = {}, points = [[7]], fixed = [{ to = 9 }], pair = [5], hashed = []");
  CHECK(value.numbers == std::vector<int>{4});
  CHECK(value.by_name.empty());
  CHECK(value.points == std::deque<float3>{
                         {7, 0, 0}
  });
  CHECK(value.fixed == std::array<edge, 2>{
                        edge{1, 9},
                        edge{3, 4}
  });
  CHECK(value.pair == std::pair<int, std::string>{5, "one"});
  CHECK(value.hashed.empty());
  CHECK(value.flags.size() == 2);

  REQUIRE_FAILS(containers, "pair = [1, \"a\", 3]", 1, 17, "too many values: this array holds 2");
  REQUIRE_FAILS(containers, "fixed = [{}, {},\n{}]", 2, 1, "too many values: this array holds 2");
  REQUIRE_FAILS(containers, "by_name = { a = {}, a = {} }", 1, 21, "given twice");
  REQUIRE_FAILS(containers, "by_number = [[1, \"a\"], [1, \"b\"]]", 1, 24, "given twice");
  REQUIRE_FAILS(containers, "by_number = [[1]]", 1, 14, "[key, value]");
  REQUIRE_FAILS(containers, "numbers = { a = 1 }", 1, 11, "expected an array, found an object");
  REQUIRE_FAILS(containers, "by_name = [1]", 1, 11, "expected an object, found an array");

  struct soa_document
  {
    ouly::soavector<edge>      edges;
    ouly::small_vector<int, 4> few;
  };
  soa_document soa;
  soa.edges.push_back(edge{1, 2});
  soa.edges.push_back(edge{3, 4});
  soa.few           = {1, 2, 3, 4, 5};
  auto const text   = otn::to_string(soa);
  auto       loaded = load<soa_document>(text);
  CHECK(otn::to_string(loaded) == text);
  REQUIRE(loaded.edges.size() == 2);
  CHECK(loaded.edges[1].get() == edge{3, 4});
  CHECK(loaded.few.size() == 5);
}

TEST_CASE("otn serializer: structs, pointers and optionals", "[otn]")
{
  account user;
  user.name_ = "me";
  user.set_balance(5);
  user.set_home({1, 2, 3});
  CHECK(round_trip(user) == "name = \"me\"\nbalance = 5\nhome = [1, 2, 3]\n");

  struct child
  {
    int                                 a = 1;
    int                                 b = 2;
    std::vector<std::unique_ptr<child>> children;
  };
  struct empty
  {};
  struct owner
  {
    child                      nested{10, 20, {}};
    std::unique_ptr<child>     unique;
    std::shared_ptr<edge>      shared;
    std::optional<edge>        maybe = edge{7, 8};
    std::optional<std::string> label;
    std::optional<node_kind>   kind;
    empty                      nothing;
  };
  owner value;
  value.unique = std::make_unique<child>(child{3, 4, {}});
  value.unique->children.push_back(std::make_unique<child>());
  value.unique->children.push_back(nullptr);
  value.shared = std::make_shared<edge>(edge{5, 6});
  value.kind   = node_kind::resample;

  auto const text   = otn::to_string(value);
  auto const loaded = load<owner>(text);
  CHECK(otn::to_string(loaded) == text);
  CHECK(text == R"(struct Edge { from, to }

nested = { a = 10, b = 20, children = [] }
unique = {
  a = 3
  b = 4
  children = [
    { a = 1, b = 2, children = [] }
    null
  ]
}
shared = Edge { 5, 6 }
maybe = Edge { 7, 8 }
label = null
kind = resample
nothing = {}
)");

  // A nested struct starts from its owner's value, a pointer and an optional from a new one
  auto const shared = value.shared;
  otn::from_string(value, "nested = { b = 5 }, unique = { a = 9 }, shared = { to = 1 }, maybe = { from = 2 }");
  CHECK(value.nested.a == 10);
  CHECK(value.nested.b == 5);
  CHECK(value.unique->a == 9);
  CHECK(value.unique->b == 2);
  CHECK(*value.shared == edge{0, 1});
  CHECK(*shared == edge{5, 6});
  CHECK(*value.maybe == edge{2, 0});

  otn::from_string(value, "unique = null, shared = null, maybe = null, label = \"null\"");
  CHECK(value.unique == nullptr);
  CHECK(value.shared == nullptr);
  CHECK_FALSE(value.maybe.has_value());
  CHECK(value.label == "null");

  // Getter and setter fields keep the owner's value as well
  struct holder
  {
    account user;
  };
  holder kept{user};
  otn::from_string(kept, "user = { balance = 6 }");
  CHECK(kept.user.name_ == "me");
  CHECK(kept.user.get_balance() == 6);

  struct views
  {
    std::string_view text;
  };
  CHECK(load<views>("text = \"in place\"").text == "in place");
  REQUIRE_FAILS(views, "text = \"a\\n\"", 1, 8, "cannot have escapes");
}

TEST_CASE("otn serializer: values by position", "[otn]")
{
  struct graph
  {
    int               version = 0;
    std::vector<node> nodes;
    std::vector<edge> edges;
    auto              operator==(graph const&) const -> bool = default;
  };
  graph const value{
   1,
   {{1, node_kind::level_curve, {0, 0}, {}},
     {2, node_kind::resample, {320, 0}, {{"Spacing", 2.5F}, {"Start Offset", 0.0F}}}},
   {{1, 2}}
  };
  CHECK(round_trip(value) == R"(struct Node { id, type, pos, params }
struct Edge { from, to }

version = 1
nodes = [
  Node { 1, level_curve, [0, 0], {} }
  Node { 2, resample, [320, 0], { Spacing = 2.5, "Start Offset" = 0 } }
]
edges = [
  Edge { 1, 2 }
]
)");

  // The order and the choice of the fields are those of the file, for each struct line on its own
  CHECK(load<graph>(R"(
struct New { params, id }
struct Old { type, id, pos }
nodes = [
  New { {}, 1, type = level_curve }
  Old { resample, 2, [320], params = { "Start Offset" = 0, Spacing = 2.5 } }
], version = 1
edges = [ Any { to = 2, from = 1 } ]
)") == value);

  CHECK(load<graph>("struct E { to, from }\nedges = [E {}, E { 5 }, { from = 2 }]").edges == std::vector<edge>{
                                                                                              {0, 0},
                                                                                              {0, 5},
                                                                                              {2, 0}
  });

  REQUIRE_FAILS(graph, "struct E { from, to }\nedges = [E { 1, 2, 3 }]", 2, 20, "too many values");
  REQUIRE_FAILS(graph, "struct E { from, to }\nedges = [E { 1, from = 3 }]", 2, 17, "'from' is given twice");
  REQUIRE_FAILS(graph, "version = 1\nversion = 1", 2, 1, "'version' is given twice");
  REQUIRE_FAILS(graph, "edges = [Edge { 1, 2 }]", 1, 17, "needs a struct 'Edge'");
  REQUIRE_FAILS(graph, "struct E { from, to }\nedges = [E { 1, x }]", 2, 17, "expected a number, found a name 'x'");

  // A field name that no struct line can hold is written with its name
  struct labelled
  {
    int         first  = 1;
    int         second = 2;
    static auto reflect() noexcept
    {
      return ouly::bind(ouly::bind<"the first", &labelled::first>(), ouly::bind<"second", &labelled::second>());
    }
    auto operator==(labelled const&) const -> bool = default;
  };
  otn::writer out;
  out.key("a");
  std::array<std::string_view, 2> const names{"the first", "second"};
  labelled const                        source{};
  ouly::detail::otn_write_object(out, "L", true, names, &ouly::detail::otn_write_field<ouly::config<>, labelled>,
                                 &source);
  CHECK(out.str() == "struct L { second }\n\na = L { 2, \"the first\" = 1 }\n");
}

TEST_CASE("otn serializer: unknown fields", "[otn]")
{
  struct document
  {
    int               a = 0;
    std::vector<edge> edges;
    int               b = 0;
  };
  std::vector<otn::warning> warnings;
  document                  value;
  otn::from_string(value, R"(struct E { from, extra, to }
a = 1
old = { deep = [1, { x = "}" }], E = E { 1, 2, 3 } }
edges = [E { 1, [9, 9], 2 }, E { 3, null, 4, more = 1 }]
b = 2)",
                   [&warnings](otn::warning const& w)
                   {
                     warnings.push_back(w);
                   });
  CHECK(value.a == 1);
  CHECK(value.b == 2);
  CHECK(value.edges == std::vector<edge>{
                        {1, 2},
                        {3, 4}
  });
  REQUIRE(warnings.size() == 3);
  CHECK(warnings[0].where_ == otn::position{3, 1});
  CHECK(warnings[0].message_ == "unknown field 'old'; its value is skipped");
  // Once for the struct line, not for every value
  CHECK(warnings[1].where_ == otn::position{1, 18});
  CHECK(warnings[1].message_ == "unknown field 'extra' in struct 'E'; its values are skipped");
  CHECK(warnings[2].where_ == otn::position{4, 46});

  // Without a sink they are ignored, but a skipped value must still be well formed
  CHECK(load<document>("old = 1, a = 5").a == 5);
  REQUIRE_FAILS(document, "old = [1, }", 1, 11, "expected ']'");
}

TEST_CASE("otn serializer: variants", "[otn]")
{
  struct document
  {
    std::vector<shape> shapes;
    auto               operator==(document const&) const -> bool = default;
  };
  document const value{
   {std::monostate{}, 5, std::string("a"), edge{1, 2}, node{1, node_kind::resample, {3, 4}, {}}}
  };
  CHECK(round_trip(value) == R"(struct edge { from, to }
struct node { id, type, pos, params }

shapes = [
  null
  count { value = 5 }
  text { value = "a" }
  edge { 1, 2 }
  node { 1, resample, [3, 4], {} }
]
)");
  CHECK(load<document>("struct count { value }\nshapes = [count { 5 }, none {}, edge { to = 1 }, count {}]") ==
        document{
         {5, std::monostate{}, edge{0, 1}, 0}
  });

  REQUIRE_FAILS(document, "shapes = [5]", 1, 11, "expected an object, found a number");
  REQUIRE_FAILS(document, "shapes = [{ value = 5 }]", 1, 11, "needs a tag that picks its type, one of: none, count");
  REQUIRE_FAILS(document, "shapes = [circle {}]", 1, 11, "unknown type 'circle', expected one of: none, count");
  REQUIRE_FAILS(document, "shapes = [count { value = 1, value = 2 }]", 1, 30, "given twice");

  // Alternatives without a usable name: the struct name, else the index
  struct unnamed
  {
    std::variant<int, float3, edge> a, b, c;
    auto                            operator==(unnamed const&) const -> bool = default;
  };
  CHECK(round_trip(unnamed{
         1, float3{1, 2, 3},
          edge{1, 2}
  }) ==
        "struct Edge { from, to }\n\na = _0 { value = 1 }\nb = _1 { value = [1, 2, 3] }\nc = Edge { 1, 2 }\n");
  REQUIRE_FAILS(unnamed, "a = null", 1, 5, "expected an object, found null");
}

TEST_CASE("otn serializer: runtime types", "[otn]")
{
  struct document
  {
    std::vector<ouly::runtime_type> items;
  };
  otn::type_registry<> registry;
  registry.bind<edge>("Link", ouly::type_id{1});
  registry.bind<int>("Int", ouly::type_id{2});
  registry.bind<std::string>("Text");
  CHECK_THROWS_AS(registry.bind<int>("Link", ouly::type_id{9}), std::invalid_argument);
  CHECK_THROWS_AS(registry.bind<bool>("Bool", ouly::type_id{2}), std::invalid_argument);
  CHECK_THROWS_AS(registry.bind<bool>("not a tag"), std::invalid_argument);

  document value;
  value.items.resize(4);
  value.items[0].id_ = ouly::type_id{1};
  value.items[0].value_.emplace<edge>(edge{1, 2});
  value.items[1].id_ = ouly::type_id{2};
  value.items[1].value_.emplace<int>(5);
  value.items[2].id_ = ouly::type_id{ouly::type_hash<std::string>()};
  value.items[2].value_.emplace<std::string>("a");

  auto const text = otn::to_string(value, registry);
  CHECK(text ==
        "struct Link { from, to }\n\nitems = [\n  Link { 1, 2 }\n  Int { value = 5 }\n  Text { value = \"a\" }\n"
        "  null\n]\n");
  document loaded;
  otn::from_string(loaded, text, registry);
  REQUIRE(loaded.items.size() == 4);
  CHECK(loaded.items[0].id_.id_ == 1);
  REQUIRE(loaded.items[0].value_.get_if<edge>() != nullptr);
  CHECK(*loaded.items[0].value_.get_if<edge>() == edge{1, 2});
  REQUIRE(loaded.items[1].value_.get_if<int>() != nullptr);
  CHECK(*loaded.items[1].value_.get_if<int>() == 5);
  CHECK_FALSE(loaded.items[3].value_.has_value());
  CHECK(otn::to_string(loaded, registry) == text);

  CHECK_THROWS_AS(otn::to_string(value), std::runtime_error);
  value.items[1].id_ = ouly::type_id{1};
  CHECK_THROWS_AS(otn::to_string(value, registry), std::runtime_error);
  REQUIRE_FAILS(document, "items = [Link {}]", 1, 10, "unknown type 'Link'");
  CHECK_THROWS_WITH(otn::from_string(loaded, "items = [{}]", registry),
                    "line 1, column 10: the object needs a tag that picks its type");
}

TEST_CASE("otn serializer: config", "[otn]")
{
  using upper = ouly::config<ouly::to_upper, ouly::cfg::mutate_enums>;
  struct document
  {
    std::string               name;
    std::map<plain_enum, int> counts;
    std::variant<int, edge>   item;
    ouly::runtime_type        any;
  };
  document value{"a", {{plain_enum::high, 1}}, 5, {}};
  value.any.id_ = ouly::type_id{1};
  value.any.value_.emplace<int>(3);

  otn::type_registry<upper> registry;
  registry.bind<int>("int", ouly::type_id{1});
  auto const text = otn::to_string(value, registry);
  CHECK(text == "NAME = \"a\"\nCOUNTS = [[7, 1]]\nITEM = _0 { VALUE = 5 }\nANY = int { VALUE = 3 }\n");
  document loaded;
  otn::from_string(loaded, text, registry);
  CHECK(otn::to_string(loaded, registry) == text);

  struct mutated
  {
    node_kind                kind = node_kind::resample;
    std::map<node_kind, int> by_kind{
     {node_kind::resample, 1}
    };
  };
  CHECK(otn::to_string<mutated, upper>(mutated{}) == "KIND = RESAMPLE\nBY_KIND = { RESAMPLE = 1 }\n");
}

namespace otn_serializer_test
{
/** Kept as it is written: its shape depends on the kind read before it */
struct node_params
{
  std::string kind;
  float       spacing = 0;
};

auto operator>>(otn::reader& in, node_params& params) -> otn::reader&
{
  in.expect(otn::event_type::begin_object);
  params.kind = in.current().text_;
  while (in.next_item())
  {
    if (params.kind == "Resample" && in.current().key_ == "Spacing")
    {
      otn::read_value(in, params.spacing);
    }
    else
    {
      in.warn(in.current().key_where_, "unknown parameter");
      in.skip();
    }
  }
  return in;
}

auto operator<<(otn::writer& out, node_params const& params) -> otn::writer&
{
  out.begin_object(params.kind);
  out.key("Spacing");
  otn::write_value(out, params.spacing);
  out.end_object();
  return out;
}
} // namespace otn_serializer_test

TEST_CASE("otn serializer: a map as the document, and own operators", "[otn]")
{
  std::map<std::string, std::vector<node_params>> value{
   {"two words", {{"Resample", 2.5F}}},
   {        "a",                   {}}
  };
  auto const text = otn::to_string(value);
  CHECK(text == "a = []\n\"two words\" = [\n  Resample { Spacing = 2.5 }\n]\n");

  decltype(value) loaded{
   {"old", {}}
  };
  int warnings = 0;
  otn::from_string(loaded, "b = [Resample { Other = { x = 1 }, Spacing = 3 }, Smooth { Spacing = 1 }]",
                   [&warnings](otn::warning const&)
                   {
                     ++warnings;
                   });
  CHECK(warnings == 2);
  REQUIRE(loaded.size() == 1);
  REQUIRE(loaded["b"].size() == 2);
  CHECK(loaded["b"][0].spacing == 3.0F);
}

TEST_CASE("otn serializer: a cycle of pointers is refused", "[otn]")
{
  struct link
  {
    std::shared_ptr<link> next;
  };
  link start;
  start.next       = std::make_shared<link>();
  start.next->next = start.next;
  CHECK_THROWS_AS(otn::to_string(start), std::runtime_error);
  start.next->next = nullptr;

  std::string text = "next = ";
  for (int i = 0; i < 100000; ++i)
  {
    text += "{ next = ";
  }
  CHECK(fail<link>(text).what_.find("nested deeper than 128") != std::string::npos);
}

TEST_CASE("otn serializer: damaged documents never crash", "[otn]")
{
  struct document
  {
    int                                          version = 0;
    std::vector<node>                            nodes;
    std::vector<shape>                           shapes;
    std::unique_ptr<edge>                        link;
    std::map<int, std::tuple<bool, std::string>> table;
    std::optional<double>                        real;
  };
  std::string const text = R"(struct Node { id, type, pos, params } // rows
struct edge { to, from }
version = 0x1F
nodes = [
  Node { 1, level_curve, [0, 0], { "Start \u00e9\uD83D\uDE00" = -1.5e-3 } }
  Node { 2, "odd kind", params = {}, old = [null, { a = "\"" }] }
]
shapes = [null, count { value = 5 }, edge { 1, 2 }, node { id = 4 }]
link = { from = 1 }
table = [[1, [true, "a"]], [2, [false, "\n"]]]
real = -inf
)";
  REQUIRE(load<document>(text).nodes.size() == 2);

  auto const attempt = [](std::string const& damaged) -> bool
  {
    // An exact allocation, so that the address sanitizer sees any read past the end
    std::unique_ptr<char[]> exact(new char[damaged.size()]);
    std::ranges::copy(damaged, exact.get());
    try
    {
      document value;
      otn::from_string(value, std::string_view(exact.get(), damaged.size()));
      return true;
    }
    catch (otn::error const& e)
    {
      REQUIRE(e.where().line_ >= 1);
      REQUIRE(e.where().column_ >= 1);
      return false;
    }
  };

  std::size_t accepted = 0;
  for (std::size_t size = 0; size <= text.size(); ++size)
  {
    accepted += attempt(text.substr(0, size)) ? 1U : 0U;
  }
  CHECK(accepted > 0);
  CHECK(accepted < text.size() / 2);

  for (std::size_t at = 0; at < text.size(); ++at)
  {
    auto damaged = text;
    damaged.erase(at, 1);
    attempt(damaged);
    for (char const c : {'\0', '"', '\\', '{', ']', '\n', ',', '=', '-', '0', 'u', '\xFF'})
    {
      damaged     = text;
      damaged[at] = c;
      attempt(damaged);
    }
  }
}
// NOLINTEND
