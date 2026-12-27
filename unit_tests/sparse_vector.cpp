
#include "ouly/containers/sparse_vector.hpp"
#include "catch2/catch_all.hpp"
#include "test_common.hpp"
#include <string>
#include <unordered_set>

// NOLINTBEGIN
template <>
struct ouly::default_config<pod>
{
  static constexpr std::uint32_t pool_size_v  = 10;
  static constexpr pod           null_v       = pod{};
  static constexpr bool          assume_pod_v = true;
};

struct zero_tracked_int_cfg
{
  static constexpr std::uint32_t pool_size_v       = 4;
  static constexpr int           null_v            = 0;
  static constexpr bool          zero_out_memory_v = true;
  static constexpr bool          assume_pod_v      = true;
};

TEST_CASE("sparse_vector: construct with allocator", "[sparse_vector][alloc]")
{
  using vec_t = ouly::sparse_vector<pod>;
  vec_t::allocator_type alloc;
  vec_t                 v1{alloc};
  vec_t                 v2{std::move(alloc)};
  v1.emplace_at(3, 1, 2);
  v2.emplace_at(5, 3, 4);
  REQUIRE(v1[3].a == 1);
  REQUIRE(v2[5].b == 4);
}

TEST_CASE("sparse_vector: Validate sparse_vector emplace", "[sparse_vector][emplace]")
{
  ouly::sparse_vector<pod> v1;
  v1.emplace_at(1, 100, 120);
  v1.emplace_at(10, 200, 220);
  v1.emplace_at(30, 300, 320);
  REQUIRE(v1.max_pools() == 4);
  REQUIRE(v1.contains(0) == false);
  REQUIRE(v1.contains(1) == true);
  REQUIRE(v1.contains(2) == false);
  REQUIRE(v1.contains(11) == false);
  REQUIRE(v1.contains(10) == true);
  REQUIRE(v1.contains(32) == false);
  REQUIRE(v1.contains(42) == false);
  REQUIRE(v1.contains(30) == true);
  REQUIRE(v1[30].a == 300);
  REQUIRE(v1[30].b == 320);
  REQUIRE(v1[1].a == 100);
  REQUIRE(v1[1].b == 120);
  REQUIRE(v1[10].a == 200);
  REQUIRE(v1[10].b == 220);
}

TEST_CASE("sparse_vector: Test view", "[sparse_vector][view]")
{
  ouly::sparse_vector<pod> v1;
  v1.emplace_at(1, 100, 120);
  v1.emplace_at(10, 200, 220);
  v1.emplace_at(30, 300, 320);

  auto view = v1.view();
  auto h0   = view[1];
  REQUIRE(h0.a == 100);
  REQUIRE(h0.b == 120);

  auto h3 = view[3];
  REQUIRE(h3.a == 0);
  REQUIRE(h3.b == 0);

  auto p = pod();
  h3     = view(43, p);
  REQUIRE(h3.a == 0);
  REQUIRE(h3.b == 0);

  h3 = view[30];
  REQUIRE(h3.a == 300);
  REQUIRE(h3.b == 320);
}

TEST_CASE("sparse_vector: Erase sparse_vector element", "[sparse_vector][erase]")
{
  ouly::sparse_vector<pod> v1;
  v1.emplace_at(1, 100, 120);
  v1.emplace_at(10, 200, 220);
  v1.emplace_at(30, 300, 320);
  v1.emplace_at(2, 500, 10);
  v1.emplace_at(3, 5, 12);
  REQUIRE(v1.max_pools() == 4);
  REQUIRE(v1[2].a == 500);
  REQUIRE(v1[2].b == 10);
  v1.erase(2);
  REQUIRE(v1.contains(2) == false);
  v1.emplace_at(2, 1, 2);
  REQUIRE(v1[2].a == 1);
  REQUIRE(v1[2].b == 2);
  auto index = v1.index(2);
  REQUIRE(v1.view().contains(index) == true);
  REQUIRE(v1.view()[index].a == 1);
}

TEST_CASE("sparse_vector: zero-filled overwrite does not inflate pool occupancy", "[sparse_vector][erase]")
{
  ouly::sparse_vector<int, zero_tracked_int_cfg> v;

  v.emplace_at(0, 10);
  v.emplace_at(1, 11);
  v.emplace_at(1, 12);

  v.erase(0);
  v.erase(1);

  REQUIRE(v.get_if(0) == nullptr);
  REQUIRE(v.get_if(1) == nullptr);
}

TEST_CASE("sparse_vector: Copy sparse_vector to another", "[sparse_vector][copy]")
{
  ouly::sparse_vector<pod> v1;
  ouly::sparse_vector<pod> v2;
  std::vector<pod>         ref;
  std::vector<bool>        idx;
  std::uint32_t            stop = range_rand<std::uint32_t>(10, 1000);

  for (std::uint32_t i = 0; i < stop; ++i)
  {
    pod data = {range_rand(1, 101), range_rand(0, 100)};

    if (range_rand(0, 4) > 2)
    {
      idx.emplace_back(true);
      ref.push_back(data);
      v1.emplace_at(i, data);
    }
    else
    {
      ref.push_back(pod{});
      idx.emplace_back(false);
    }
  }

  v2 = v1;
  REQUIRE(v2.max_pools() == v1.max_pools());
  for (std::uint32_t i = 0; i < stop; ++i)
  {
    REQUIRE(v2.contains(i) == idx[i]);
    if (idx[i])
      REQUIRE(v2.at(i) == ref[i]);
  }

  for (std::uint32_t i = 0; i < stop; ++i)
  {
    if (range_rand(0, 4) > 2 && v2.contains(i))
    {
      v2.erase(i);
      ref[i] = pod{};
      idx[i] = false;
    }
  }

  for (std::uint32_t i = 0; i < stop; ++i)
  {
    REQUIRE(v2.contains(i) == idx[i]);
    if (idx[i])
      REQUIRE(v2.at(i) == ref[i]);
  }
}

TEST_CASE("sparse_vector: Move sparse_vector to another", "[sparse_vector][move]")
{
  ouly::sparse_vector<pod> v1;
  ouly::sparse_vector<pod> v2;
  std::vector<pod>         ref;
  std::vector<bool>        idx;
  std::uint32_t            stop = range_rand<std::uint32_t>(10, 1000);

  for (std::uint32_t i = 0; i < stop; ++i)
  {
    pod data = {range_rand(1, 101), range_rand(0, 100)};

    if (range_rand(0, 4) > 2)
    {
      idx.emplace_back(true);
      ref.push_back(data);
      v1.emplace_at(i, data);
    }
    else
    {
      ref.push_back(pod{});
      idx.emplace_back(false);
    }
  }

  v2 = std::move(v1);
  REQUIRE(v2.max_pools() != v1.max_pools());
  for (std::uint32_t i = 0; i < stop; ++i)
  {
    REQUIRE(v2.contains(i) == idx[i]);
    if (idx[i])
      REQUIRE(v2.at(i) == ref[i]);
  }
  v1 = std::move(v2);
  REQUIRE(v2.max_pools() != v1.max_pools());
  for (std::uint32_t i = 0; i < stop; ++i)
  {
    REQUIRE(v1.contains(i) == idx[i]);
    if (idx[i])
      REQUIRE(v1.at(i) == ref[i]);
  }
}

struct untracked_pod
{
  static constexpr std::uint32_t pool_size_v             = 4;
  static constexpr pod           null_v                  = pod{};
  static constexpr bool          disable_pool_tracking_v = true;
};

TEST_CASE("sparse_vector: for_each", "[sparse_vector][for_each]")
{
  ouly::sparse_vector<std::string, untracked_pod> v1;
  std::uint32_t                                   stop = range_rand<std::uint32_t>(100, 1000);

  for (std::uint32_t i = 0; i < stop; ++i)
  {
    v1.emplace_back(std::to_string(i));
  }

  for (int i = 0; i < 20; ++i)
  {
    uint32_t start = stop / range_rand<std::uint32_t>(2, 200);
    uint32_t end   = stop / range_rand<std::uint32_t>(1, 2);
    v1.for_each(
     [&start](std::string const& v)
     {
       REQUIRE(v == std::to_string(start++));
     },
     start, end);
  }
}

TEST_CASE("sparse_vector: unordered_merge", "[sparse_vector][unordered_merge]")
{
  for (int n = 0; n < 20; ++n)
  {
    ouly::sparse_vector<std::string, untracked_pod> v1;
    ouly::sparse_vector<std::string, untracked_pod> v2;
    std::unordered_set<std::string>                 check;
    std::uint32_t                                   stop = range_rand<std::uint32_t>(10, 200);

    for (std::uint32_t i = 0; i < stop; ++i)
    {
      auto val = std::to_string(i);
      check.emplace(val);
      v1.emplace_back(val);
    }

    for (std::uint32_t i = 0; i < stop; ++i)
    {
      auto val = std::to_string(i + stop);
      check.emplace(val);
      v2.emplace_back(val);
    }

    v1.unordered_merge(std::move(v2));

    v1.for_each(
     [&](std::string const& v)
     {
       REQUIRE(check.count(v) == 1);
     });

    for (int i = 0; i < 20; ++i)
    {
      uint32_t start = range_rand<std::uint32_t>(0, stop);
      uint32_t end   = range_rand<std::uint32_t>(0, stop);
      if (start > end)
        std::swap(start, end);
      v1.for_each(
       [&](std::string const& v)
       {
         REQUIRE(check.count(v) == 1);
       },
       start, end);
    }

    v1.for_each(
     [&](std::string const& v)
     {
       REQUIRE(check.erase(v) == 1);
     });

    REQUIRE(check.empty() == true);
  }
}

TEST_CASE("sparse_vector: unordered_merge iterator", "[sparse_vector][unordered_merge]")
{
  ouly::sparse_vector<std::string, untracked_pod>              merged;
  std::vector<ouly::sparse_vector<std::string, untracked_pod>> v1;
  std::unordered_set<std::string>                              check;
  for (int n = 0; n < 20; ++n)
  {
    std::uint32_t stop = range_rand<std::uint32_t>(10, 200);
    v1.emplace_back();
    auto& v = v1.back();
    for (std::uint32_t i = 0; i < stop; ++i)
    {
      auto val = std::to_string(i + n * 200);
      check.emplace(val);
      v.emplace_back(val);
    }
  }

  merged.unordered_merge(v1.begin(), v1.end());
  merged.for_each(
   [&](std::string const& v)
   {
     REQUIRE(check.erase(v) == 1);
   });

  REQUIRE(check.empty() == true);
}

TEST_CASE("sparse_vector: fill", "[sparse_vector][fill]")
{
  ouly::sparse_vector<int, ouly::config<ouly::cfg::pool_size<20>>> vv;
  for (int n = 0; n < 200; ++n)
  {
    std::uint32_t stop = range_rand<std::uint32_t>(10, 200);
    vv.emplace_back(stop);
  }

  decltype(vv) other = vv;

  vv.for_each(
   [&](uint32_t idx, int const& v)
   {
     REQUIRE(other.at(idx) == v);
   });

  vv.fill(0xbadf00d);
  vv.for_each(
   [&](int const& v)
   {
     REQUIRE(0xbadf00d == v);
   });
}

TEST_CASE("sparse_vector: Test swap functionality", "[sparse_vector][swap]")
{
  ouly::sparse_vector<pod> v1;
  v1.emplace_at(1, 100, 120);
  v1.emplace_at(10, 200, 220);

  ouly::sparse_vector<pod> v2;
  v2.emplace_at(5, 500, 520);
  v2.emplace_at(15, 600, 620);
  v2.emplace_at(25, 700, 720);

  // Store original values
  pod         v1_1_orig    = v1[1];
  pod         v1_10_orig   = v1[10];
  pod         v2_5_orig    = v2[5];
  pod         v2_15_orig   = v2[15];
  pod         v2_25_orig   = v2[25];
  std::size_t v1_size_orig = v1.size();
  std::size_t v2_size_orig = v2.size();

  // Test member swap
  v1.swap(v2);

  // Verify values are swapped
  REQUIRE(v1.size() == v2_size_orig);
  REQUIRE(v2.size() == v1_size_orig);

  REQUIRE(v1.contains(5) == true);
  REQUIRE(v1.contains(15) == true);
  REQUIRE(v1.contains(25) == true);
  REQUIRE(v1.contains(1) == false);
  REQUIRE(v1.contains(10) == false);

  REQUIRE(v2.contains(1) == true);
  REQUIRE(v2.contains(10) == true);
  REQUIRE(v2.contains(5) == false);
  REQUIRE(v2.contains(15) == false);
  REQUIRE(v2.contains(25) == false);

  REQUIRE(v1[5].a == v2_5_orig.a);
  REQUIRE(v1[5].b == v2_5_orig.b);
  REQUIRE(v1[15].a == v2_15_orig.a);
  REQUIRE(v1[15].b == v2_15_orig.b);
  REQUIRE(v1[25].a == v2_25_orig.a);
  REQUIRE(v1[25].b == v2_25_orig.b);

  REQUIRE(v2[1].a == v1_1_orig.a);
  REQUIRE(v2[1].b == v1_1_orig.b);
  REQUIRE(v2[10].a == v1_10_orig.a);
  REQUIRE(v2[10].b == v1_10_orig.b);

  // Test friend swap function
  swap(v1, v2);

  // Should be back to original state
  REQUIRE(v1.size() == v1_size_orig);
  REQUIRE(v2.size() == v2_size_orig);

  REQUIRE(v1[1].a == v1_1_orig.a);
  REQUIRE(v1[1].b == v1_1_orig.b);
  REQUIRE(v1[10].a == v1_10_orig.a);
  REQUIRE(v1[10].b == v1_10_orig.b);

  REQUIRE(v2[5].a == v2_5_orig.a);
  REQUIRE(v2[5].b == v2_5_orig.b);
  REQUIRE(v2[15].a == v2_15_orig.a);
  REQUIRE(v2[15].b == v2_15_orig.b);
  REQUIRE(v2[25].a == v2_25_orig.a);
  REQUIRE(v2[25].b == v2_25_orig.b);
}
// NOLINTEND
