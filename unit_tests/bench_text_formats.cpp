#define ANKERL_NANOBENCH_IMPLEMENT
#include "nanobench.h"
#include "ouly/serializers/lite_yml.hpp"
#include "ouly/serializers/otn.hpp"
#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

// Reads and writes the same object as YAML and as OTN, with the fields by name and by position.

// NOLINTBEGIN
struct named_node
{
  int                  id = 0;
  std::string          type;
  std::array<float, 2> pos{};
  float                spacing = 0;
  bool                 enabled = false;
  std::vector<int>     links;
};

struct positional_node : named_node
{
  static auto reflect() noexcept
  {
    return ouly::bind(ouly::bind<"id", &positional_node::id>(), ouly::bind<"type", &positional_node::type>(),
                      ouly::bind<"pos", &positional_node::pos>(), ouly::bind<"spacing", &positional_node::spacing>(),
                      ouly::bind<"enabled", &positional_node::enabled>(),
                      ouly::bind<"links", &positional_node::links>());
  }
};

template <>
inline constexpr std::string_view ouly::otn::struct_name<positional_node> = "Node";

template <typename Node>
struct document
{
  int               version = 1;
  std::vector<Node> nodes;
};

template <typename Node>
auto make_document() -> document<Node>
{
  constexpr int  count = 10000;
  document<Node> doc;
  for (int i = 0; i < count; ++i)
  {
    Node node;
    node.id      = i;
    node.type    = i % 3 == 0 ? "resample_path" : "level_curve";
    node.pos     = {static_cast<float>(i) * 0.37F, static_cast<float>(i % 97) * -1.5F};
    node.spacing = static_cast<float>(i) / 7.0F;
    node.enabled = i % 2 == 0;
    node.links   = {i, i + 1, i + 2};
    doc.nodes.push_back(node);
  }
  return doc;
}

template <typename Doc>
void run(ankerl::nanobench::Bench& bench, char const* name, Doc const& doc, auto const& write, auto const& read)
{
  std::string const text = write(doc);
  std::printf("%s: %zu bytes\n", name, text.size());
  bench.batch(doc.nodes.size()).unit("node");
  bench.run(std::string("read  ") + name,
            [&]
            {
              Doc loaded;
              read(loaded, text);
              ankerl::nanobench::doNotOptimizeAway(loaded.nodes.size());
            });
  bench.run(std::string("write ") + name,
            [&]
            {
              ankerl::nanobench::doNotOptimizeAway(write(doc).size());
            });
}

int main()
{
  auto const named      = make_document<named_node>();
  auto const positional = make_document<positional_node>();

  auto const write_yaml = [](auto const& doc)
  {
    return ouly::yml::to_string(doc);
  };
  auto const read_yaml = [](auto& doc, std::string const& text)
  {
    ouly::yml::from_string(doc, text);
  };
  auto const write_otn = [](auto const& doc)
  {
    return ouly::otn::to_string(doc);
  };
  auto const read_otn = [](auto& doc, std::string const& text)
  {
    ouly::otn::from_string(doc, text);
  };

  ankerl::nanobench::Bench bench;
  bench.title("text formats").relative(true).minEpochIterations(10);
  run(bench, "yaml", named, write_yaml, read_yaml);
  run(bench, "otn, named", named, write_otn, read_otn);
  run(bench, "otn, positional", positional, write_otn, read_otn);
  return 0;
}
// NOLINTEND
