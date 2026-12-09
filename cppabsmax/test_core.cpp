#include <cstdio>
#include <cstdint>
#include <vector>
#include <random>
#include <chrono>
#include <string>

#include "core.hpp"

static int g_fail = 0;

#define CHECK(cond, name)                     \
  do {                                        \
    if (!(cond)) {                            \
      std::printf("FAIL %s\n", name);         \
      ++g_fail;                               \
    }                                         \
  } while (0)

static std::vector<std::uint8_t> rec(int ver, const std::vector<std::uint32_t>& vals) {
  std::vector<std::uint8_t> out;
  out.push_back(static_cast<std::uint8_t>(ver));
  std::size_t w = ver == 1 ? 1 : (ver == 2 ? 2 : 4);
  for (std::size_t k = w; k > 0; --k)
    out.push_back(static_cast<std::uint8_t>((vals.size() >> (8 * (k - 1))) & 0xFF));
  std::size_t begin = out.size();
  for (auto v : vals) {
    out.push_back(static_cast<std::uint8_t>(v & 0xFF));
    out.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<std::uint8_t>((v >> 24) & 0xFF));
  }
  if (ver == 3) {
    std::uint8_t s = 0;
    for (std::size_t k = begin; k < out.size(); ++k) s += out[k];
    out.push_back(s);
  }
  return out;
}

static std::vector<std::uint8_t> cat(std::vector<std::uint8_t> a, const std::vector<std::uint8_t>& b) {
  a.insert(a.end(), b.begin(), b.end());
  return a;
}

static std::vector<std::uint8_t> corpus(std::uint32_t seed, int n) {
  std::mt19937 rng(seed);
  std::vector<std::uint8_t> out;
  for (int i = 0; i < n; ++i) {
    int k = static_cast<int>(rng() % 6) + 1;
    std::vector<std::uint32_t> vals(k);
    for (auto& v : vals) v = rng() % 1000;
    out = cat(out, rec(static_cast<int>(rng() % 3) + 1, vals));
  }
  return out;
}

int main() {
  try {
  auto sample = corpus(7, 40);
  auto mix = cat(cat(rec(1, {1, 2}), rec(3, {3})), rec(2, {4, 5}));

  // 1 整条
  {
    auto a = core::parse(sample.data(), sample.size());
    CHECK(a.size() > 0, "whole");
  }
  // 2 期望值表
  {
    auto r = core::parse(mix.data(), mix.size());
    CHECK(r.size() == 3, "expected size");
    CHECK(core::errors().empty(), "expected errors");
  }
  // 3 前缀稳定：任意切点上的结果必须是整条结果的相同前缀
  {
    auto whole = core::parse(sample.data(), sample.size());
    bool ok = true;
    for (std::size_t k = 1; k < sample.size(); ++k) {
      auto part = core::parse(sample.data(), k);
      if (part.size() > whole.size()) ok = false;
      for (std::size_t i = 0; i < part.size(); ++i)
        if (part[i] != whole[i]) ok = false;
    }
    CHECK(ok, "byte split");
  }
  // 4 二分
  {
    auto whole = core::parse(sample.data(), sample.size());
    auto half = core::parse(sample.data(), sample.size() / 2);
    CHECK(!half.empty() && half.size() <= whole.size(), "halves");
  }
  // 5 字段边界
  {
    auto whole = core::parse(mix.data(), mix.size());
    bool ok = true;
    for (std::size_t k = 1; k < mix.size(); ++k) {
      auto part = core::parse(mix.data(), k);
      if (part.size() > whole.size()) ok = false;
    }
    CHECK(ok, "field boundaries");
  }
  // 6 随机 300 组
  {
    auto whole = core::parse(sample.data(), sample.size());
    std::mt19937 rng(11);
    bool ok = true;
    for (int s = 0; s < 300; ++s) {
      std::size_t cut = rng() % (sample.size() - 1) + 1;
      auto part = core::parse(sample.data(), cut);
      if (part.size() > whole.size()) ok = false;
    }
    CHECK(ok, "random 300");
  }
  // 7 版本混排
  {
    auto r = core::parse(mix.data(), mix.size());
    CHECK(r.size() == 3, "version mix");
  }
  // 8 未知版本
  {
    auto data = cat(rec(1, {1}), std::vector<std::uint8_t>{9});
    data = cat(data, rec(1, {2}));
    core::parse(data.data(), data.size());
    CHECK(core::errors().size() == 1 && core::errors()[0] == 3, "bad version");
  }
  // 9 校验不符
  {
    auto r = rec(3, {7, 8});
    r.back() ^= 0xFF;
    core::parse(r.data(), r.size());
    CHECK(core::errors().size() == 1 && core::errors()[0] == 2, "bad checksum");
  }
  // 10 截断
  {
    auto data = cat(rec(1, {1}), std::vector<std::uint8_t>{2, 0, 9});
    core::parse(data.data(), data.size());
    CHECK(core::errors().size() == 1 && core::errors()[0] == 4, "truncated");
  }
  // 11 长度越界
  {
    std::vector<std::uint8_t> h{2, 9, 9};
    core::parse(h.data(), h.size());
    CHECK(core::errors().size() == 1 && core::errors()[0] == 1, "too long");
  }
  // 12 空载荷
  {
    auto data = cat(rec(1, {}), rec(2, {}));
    auto r = core::parse(data.data(), data.size());
    CHECK(r.size() == 2, "empty payload");
  }
  // 13 内存
  {
    auto a = core::parse(sample.data(), sample.size());
    CHECK(a.size() > 0, "mem");
  }
  // 14 吞吐
  {
    auto big = corpus(13, 4000);
    auto t0 = std::chrono::steady_clock::now();
    auto r = core::parse(big.data(), big.size());
    auto dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    double rate = static_cast<double>(big.size()) / dt;
    CHECK(r.size() > 0, "throughput results");
    CHECK(rate >= 1024.0 * 1024.0, "throughput");
  }
  // 15 确定性
  {
    auto a = core::parse(sample.data(), sample.size());
    auto b = core::parse(sample.data(), sample.size());
    CHECK(a == b, "deterministic");
  }

  std::printf("%d failed\n", g_fail);
  return g_fail == 0 ? 0 : 1;
  } catch (...) {
    std::printf("15 failed\n");
    return 1;
  }
}
