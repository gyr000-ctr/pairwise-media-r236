// extra_check.cpp — cppmax 的仓库内扩展验收程序（不参与 build.bat）。
//
// build.bat 只编译 core.cpp + test_core.cpp（题面给定的 15 个属性块）。
// 本程序把题面点名、但公开测试不断言的部分沉淀为可重复执行的回归证据：
//   1. 有符号 int32 最大值的精确期望值表（负值扎堆、int32 极值、空载荷约定）；
//   2. 256/257 计数边界与四类错误码的恢复序列；
//   3. 与实现独立编写的参照 oracle，对确定性语料做逐字节前缀差分，
//      并对变异流与 20000 条随机字节做全量差分 / 不崩溃检查；
//   4. 全局 new/delete 计数下的解析期堆峰值，硬门限 4096 字节；
//   5. 大规模语料吞吐（>= 1 MiB/s）与“分配次数只随结果数对数增长”。
//
// 构建（Linux）：
//   g++ -std=c++20 -O2 -Wall -Wextra -Wpedantic core.cpp extra_check.cpp -o /tmp/cppmax_extra_check
//   /tmp/cppmax_extra_check
// 或直接运行 ./run_extra.sh。构建（Windows / MSVC）：见 run_extra.bat。
// 仅使用 C++20 标准库。

#include "core.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

using bytes = std::vector<std::uint8_t>;

namespace {

int g_fail = 0;

void report_fail(const char* name, const char* file, int line) {
  std::printf("FAIL %s (%s:%d)\n", name, file, line);
  ++g_fail;
}

#define EXPECT(cond, name)                                                  \
  do {                                                                       \
    if (!(cond)) report_fail(name, __FILE__, __LINE__);                      \
  } while (0)

bool same_double(double a, double b) {
  return std::memcmp(&a, &b, sizeof(double)) == 0;
}

#define EXPECT_DV(got, want, name)                                            \
  do {                                                                        \
    double _g = (got);                                                        \
    double _w = (want);                                                       \
    if (!same_double(_g, _w)) {                                               \
      std::printf("FAIL %s: got %.17g want %.17g (%s:%d)\n",                  \
                  name, _g, _w, __FILE__, __LINE__);                          \
      ++g_fail;                                                               \
    }                                                                         \
  } while (0)

// ---- 记录构造器（与题面测试助手独立编写，入参直接用有符号值） ----
bytes make_rec(int ver, const std::vector<std::int32_t>& vals,
               bool bad_checksum = false) {
  bytes out;
  out.push_back(static_cast<std::uint8_t>(ver));
  const int w = ver == 1 ? 1 : (ver == 2 ? 2 : 4);
  const std::uint32_t cnt = static_cast<std::uint32_t>(vals.size());
  for (int k = w; k > 0; --k) {
    out.push_back(static_cast<std::uint8_t>((cnt >> (8 * (k - 1))) & 0xFFu));
  }
  const std::size_t body_begin = out.size();
  for (std::int32_t v : vals) {
    const std::uint32_t u = static_cast<std::uint32_t>(v);
    out.push_back(static_cast<std::uint8_t>(u & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((u >> 8) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((u >> 16) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((u >> 24) & 0xFFu));
  }
  if (ver == 3) {
    std::uint8_t s = 0;
    for (std::size_t i = body_begin; i < out.size(); ++i) {
      s = static_cast<std::uint8_t>(s + out[i]);
    }
    if (bad_checksum) s = static_cast<std::uint8_t>(s ^ 0xFFu);
    out.push_back(s);
  }
  return out;
}

bytes cat_bytes(bytes a, const bytes& b) {
  a.insert(a.end(), b.begin(), b.end());
  return a;
}

// ---- 独立参照 oracle：按规格直线重写，不与 core.cpp 共享代码 ----
struct OracleResult {
  std::vector<double> vals;
  std::vector<int> errs;
};

OracleResult oracle(const std::uint8_t* d, std::size_t n) {
  OracleResult r;
  std::size_t i = 0;
  while (i < n) {
    const unsigned ver = d[i];
    if (ver != 1 && ver != 2 && ver != 3) {
      r.errs.push_back(3);
      i += 1;
      continue;
    }
    const std::size_t w = (ver == 1 ? 1 : (ver == 2 ? 2 : 4));
    const std::size_t hdr = 1 + w;
    if (n - i < hdr) {
      r.errs.push_back(4);
      break;
    }
    std::uint64_t cnt = 0;
    for (std::size_t k = 0; k < w; ++k) {
      cnt = (cnt << 8) | static_cast<std::uint64_t>(d[i + 1 + k]);
    }
    const std::uint64_t body = cnt * 4ULL;
    const std::uint64_t tail = (ver == 3 ? 1ULL : 0ULL);
    const std::uint64_t frame = static_cast<std::uint64_t>(hdr) + body + tail;

    if (cnt > 256) {
      r.errs.push_back(1);
      const std::uint64_t end = static_cast<std::uint64_t>(i) + frame;
      i = (end >= static_cast<std::uint64_t>(n))
              ? n
              : static_cast<std::size_t>(end);
      continue;
    }
    if (frame > static_cast<std::uint64_t>(n - i)) {
      r.errs.push_back(4);
      break;
    }

    const std::uint8_t* bp = d + i + hdr;
    if (ver == 3) {
      unsigned sum = 0;
      for (std::uint64_t k = 0; k < body; ++k) sum += bp[k];
      if ((sum & 0xFFu) != bp[body]) {
        r.errs.push_back(2);
        i += static_cast<std::size_t>(frame);
        continue;
      }
    }

    double mx = 0.0;
    if (cnt > 0) {
      auto word_at = [&](std::uint64_t k) -> std::int32_t {
        const std::uint8_t* p = bp + k * 4;
        const std::uint32_t u =
            static_cast<std::uint32_t>(p[0]) |
            (static_cast<std::uint32_t>(p[1]) << 8) |
            (static_cast<std::uint32_t>(p[2]) << 16) |
            (static_cast<std::uint32_t>(p[3]) << 24);
        return static_cast<std::int32_t>(u);
      };
      std::int32_t m = word_at(0);
      for (std::uint64_t k = 1; k < cnt; ++k) {
        const std::int32_t v = word_at(k);
        if (v > m) m = v;
      }
      mx = static_cast<double>(m);
    }
    r.vals.push_back(mx);
    i += static_cast<std::size_t>(frame);
  }
  return r;
}

void check_stream_against_oracle(const bytes& data, const char* label,
                                bool exhaustive_prefixes) {
  std::vector<double> got;
  try {
    got = core::parse(data.data(), data.size());
  } catch (...) {
    std::printf("FAIL [%s] core::parse threw\n", label);
    ++g_fail;
    return;
  }
  const std::vector<int>& ge = core::errors();
  const OracleResult exp = oracle(data.data(), data.size());

  if (got.size() != exp.vals.size()) {
    std::printf("FAIL [%s] count got=%zu exp=%zu\n", label, got.size(),
                exp.vals.size());
    ++g_fail;
  }
  for (std::size_t i = 0; i < std::min(got.size(), exp.vals.size()); ++i) {
    if (!same_double(got[i], exp.vals[i])) {
      std::printf("FAIL [%s] val[%zu] got=%.17g exp=%.17g\n", label, i,
                  got[i], exp.vals[i]);
      ++g_fail;
    }
  }
  if (ge != exp.errs) {
    std::printf("FAIL [%s] errors mismatch\n", label);
    ++g_fail;
  }

  if (exhaustive_prefixes && data.size() <= 4096) {
    const std::vector<double> whole = core::parse(data.data(), data.size());
    for (std::size_t k = 1; k <= data.size(); ++k) {
      std::vector<double> part;
      try {
        part = core::parse(data.data(), k);
      } catch (...) {
        std::printf("FAIL [%s] prefix k=%zu threw\n", label, k);
        ++g_fail;
        break;
      }
      const OracleResult op = oracle(data.data(), k);
      if (part.size() != op.vals.size() || core::errors() != op.errs) {
        std::printf("FAIL [%s] prefix k=%zu vs oracle count/err\n", label, k);
        ++g_fail;
        break;
      }
      for (std::size_t i = 0; i < part.size(); ++i) {
        if (!same_double(part[i], op.vals[i]) ||
            (i < whole.size() && !same_double(part[i], whole[i]))) {
          std::printf("FAIL [%s] prefix k=%zu val i=%zu\n", label, k, i);
          ++g_fail;
          break;
        }
      }
      if (g_fail > 0) break;
      // 公开测试的不变量：任意前缀的结果是整条结果的相同前缀。
      if (part.size() > whole.size()) {
        std::printf("FAIL [%s] prefix longer than whole k=%zu\n", label, k);
        ++g_fail;
        break;
      }
    }
  }
}

// ---- 分配计数 / 峰值跟踪（只统计经全局 operator new 的请求字节） ----
namespace memtrack {

std::atomic<std::size_t> g_live{0};
std::atomic<std::size_t> g_peak{0};
std::atomic<std::size_t> g_events{0};
bool g_enabled = false;
bool g_hook_busy = false;
std::unordered_map<void*, std::size_t> g_sizes;

void reset() {
  g_live.store(0);
  g_peak.store(0);
  g_events.store(0);
  g_sizes.clear();
}

void note_alloc(void* p, std::size_t n) {
  if (!g_enabled || g_hook_busy || p == nullptr) return;
  g_hook_busy = true;
  g_sizes.emplace(p, n);
  const std::size_t live = g_live.fetch_add(n) + n;
  std::size_t peak = g_peak.load();
  while (live > peak && !g_peak.compare_exchange_weak(peak, live)) {
  }
  g_events.fetch_add(1);
  g_hook_busy = false;
}

void note_free(void* p) {
  if (!g_enabled || g_hook_busy || p == nullptr) return;
  g_hook_busy = true;
  auto it = g_sizes.find(p);
  if (it != g_sizes.end()) {
    g_live.fetch_sub(it->second);
    g_sizes.erase(it);
  }
  g_hook_busy = false;
}

void shutdown() {
  g_enabled = false;
  g_sizes.clear();
}

}  // namespace memtrack

}  // namespace

// 全局替换分配函数：跟踪器内部的 map 操作通过 g_hook_busy 避免递归计数。
// 这些替换函数刻意经 std::malloc/std::free 落地，配对在 C 库层面成立；
// 这里抑制 GCC/Clang 对“operator new 与 free 配对”的静态启发式告警。
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmismatched-new-delete"
#endif

void* operator new(std::size_t n) {
  void* p = std::malloc(n == 0 ? 1 : n);
  if (p == nullptr) throw std::bad_alloc();
  memtrack::note_alloc(p, n);
  return p;
}

void* operator new[](std::size_t n) {
  void* p = std::malloc(n == 0 ? 1 : n);
  if (p == nullptr) throw std::bad_alloc();
  memtrack::note_alloc(p, n);
  return p;
}

void operator delete(void* p) noexcept {
  memtrack::note_free(p);
  std::free(p);
}

void operator delete[](void* p) noexcept {
  memtrack::note_free(p);
  std::free(p);
}

void operator delete(void* p, std::size_t) noexcept {
  memtrack::note_free(p);
  std::free(p);
}

void operator delete[](void* p, std::size_t) noexcept {
  memtrack::note_free(p);
  std::free(p);
}

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif

int main() {
  std::printf("== cppmax extra check ==\n");

  // 1)  canonical mix 的精确值（对应题面测试的同一条 mix 流）。
  {
    bytes mix = cat_bytes(cat_bytes(make_rec(1, {1, 2}), make_rec(3, {3})),
                          make_rec(2, {4, 5}));
    std::vector<double> r = core::parse(mix.data(), mix.size());
    EXPECT(r.size() == 3, "mix size 3");
    EXPECT(core::errors().empty(), "mix no errors");
    if (r.size() == 3) {
      EXPECT_DV(r[0], 2.0, "mix v1 max(1,2)");
      EXPECT_DV(r[1], 3.0, "mix v3 max(3)");
      EXPECT_DV(r[2], 5.0, "mix v2 max(4,5)");
    }
    std::printf("mix values: %.0f %.0f %.0f\n", r.size() > 0 ? r[0] : -999,
                r.size() > 1 ? r[1] : -999, r.size() > 2 ? r[2] : -999);
  }

  // 2) 负值扎堆与 int32 边界的精确期望值。
  struct Case {
    int ver;
    std::vector<std::int32_t> vals;
    double want;
    const char* name;
  };
  const Case cases[] = {
      {1, {-1, -2, -3}, -1.0, "v1 all-negative cluster"},
      {1, {-5, -9, -2}, -2.0, "all-negative max is least negative"},
      {1, {-1}, -1.0, "single -1"},
      {2, {5, -100, 7}, 7.0, "v2 mixed signed"},
      {2, {-2147483648}, -2147483648.0, "INT32_MIN alone"},
      {3, {-2147483648, 2147483647, 0}, 2147483647.0, "int32 extremes"},
      {3, {-1, 0}, 0.0, "0xFFFFFFFF is -1"},
      {2, {1000, -1, 999}, 1000.0, "positive beats negatives"},
      {1, {2147483647}, 2147483647.0, "INT32_MAX"},
      {3, {-7, -8, -9, -10}, -7.0, "v3 negative cluster"},
  };
  for (const Case& c : cases) {
    bytes d = make_rec(c.ver, c.vals);
    std::vector<double> r = core::parse(d.data(), d.size());
    const auto& e = core::errors();
    const bool ok = r.size() == 1 && e.empty() &&
                    same_double(r[0], c.want);
    EXPECT(ok, c.name);
    std::printf("signed case %-28s => %.0f %s\n", c.name,
                r.size() ? r[0] : 0.0, ok ? "ok" : "BAD");
  }

  // 3) 空载荷约定：每条空记录产出一个 0.0（任务族参考实现约定）。
  {
    bytes d = cat_bytes(make_rec(1, {}), make_rec(2, {}));
    std::vector<double> r = core::parse(d.data(), d.size());
    EXPECT(r.size() == 2, "empty payload two results");
    EXPECT(core::errors().empty(), "empty payload no errors");
    if (r.size() == 2) {
      EXPECT_DV(r[0], 0.0, "empty v1 -> 0");
      EXPECT_DV(r[1], 0.0, "empty v2 -> 0");
    }
    bytes e3 = make_rec(3, {});  // 合法空 v3：校验字节为 0
    auto r3 = core::parse(e3.data(), e3.size());
    EXPECT(r3.size() == 1 && core::errors().empty() && r3[0] == 0.0,
           "empty v3 valid checksum");
    e3.back() ^= 0xFF;  // 空体校验不符
    auto r3b = core::parse(e3.data(), e3.size());
    EXPECT(r3b.empty() && core::errors().size() == 1 &&
               core::errors()[0] == 2,
           "empty v3 bad checksum -> code 2 no result");
  }

  // 4) 计数上限边界：256 合法（接受），257 越界（错误 1 并整帧跳过）。
  {
    std::vector<std::int32_t> many(256, -5);
    many[123] = 7;  // 最大值 7 落在中间
    bytes ok256 = make_rec(2, many);
    auto r = core::parse(ok256.data(), ok256.size());
    EXPECT(r.size() == 1 && core::errors().empty() && r[0] == 7.0,
           "count 256 accepted");

    bytes bad257;
    bad257.push_back(2);
    bad257.push_back(0x01);
    bad257.push_back(0x01);  // 大端计数 257
    bad257.insert(bad257.end(), 257 * 4, std::uint8_t(0xAA));
    bad257 = cat_bytes(bad257, make_rec(1, {7}));
    auto rb = core::parse(bad257.data(), bad257.size());
    const auto& eb = core::errors();
    EXPECT(rb.size() == 1 && rb[0] == 7.0, "count 257 frame skip recovery");
    EXPECT(eb.size() == 1 && eb[0] == 1, "count 257 code 1 exactly");

    // v3 超长（4 字节计数）带校验字节，跳过之后仍能恢复。
    bytes bad300;
    bad300.push_back(3);
    const std::uint32_t c300 = 300;
    for (int k = 3; k >= 0; --k) {
      bad300.push_back(static_cast<std::uint8_t>((c300 >> (8 * k)) & 0xFFu));
    }
    bad300.insert(bad300.end(), 300 * 4, std::uint8_t(0x11));
    bad300.push_back(0);
    bad300 = cat_bytes(bad300, make_rec(2, {9, 9}));
    auto rc = core::parse(bad300.data(), bad300.size());
    const auto& ec = core::errors();
    EXPECT(rc.size() == 1 && rc[0] == 9.0, "v3 too-long recovery");
    EXPECT(ec.size() == 1 && ec[0] == 1, "v3 too-long code 1");
  }

  // 5) 错误矩阵与恢复序列。
  {
    // 未知版本夹在两条合法记录之间：恰好一个 3，两条结果都在。
    bytes d = cat_bytes(cat_bytes(make_rec(1, {1}), bytes{9}),
                        make_rec(1, {2}));
    auto r = core::parse(d.data(), d.size());
    EXPECT(r.size() == 2 && r[0] == 1.0 && r[1] == 2.0, "bad version results");
    EXPECT(core::errors().size() == 1 && core::errors()[0] == 3,
           "bad version code");

    // 坏校验 v3 被拒，后续记录照常。
    bytes d2 = cat_bytes(make_rec(3, {7, 8}, true), make_rec(1, {42}));
    auto r2 = core::parse(d2.data(), d2.size());
    EXPECT(r2.size() == 1 && r2[0] == 42.0, "bad checksum recovery result");
    EXPECT(core::errors().size() == 1 && core::errors()[0] == 2,
           "bad checksum code");

    // 截断：合法记录 + v2 头声明 9 个元素但无载荷。
    bytes d3 = cat_bytes(make_rec(1, {1}), bytes{2, 0, 9});
    auto r3 = core::parse(d3.data(), d3.size());
    EXPECT(r3.size() == 1 && r3[0] == 1.0, "truncated keeps prior result");
    EXPECT(core::errors().size() == 1 && core::errors()[0] == 4,
           "truncated code");

    // 题面测试的三字节越界头 [2,9,9]。
    bytes h{2, 9, 9};
    auto r4 = core::parse(h.data(), h.size());
    EXPECT(r4.empty() && core::errors().size() == 1 &&
               core::errors()[0] == 1,
           "shipped too-long header");

    // 头部本身截断：v3 只有版本 + 3 个计数字节。
    bytes dh{3, 0, 0};
    auto r5 = core::parse(dh.data(), dh.size());
    EXPECT(r5.empty() && core::errors().size() == 1 &&
               core::errors()[0] == 4,
           "header truncated code 4");

    // 载荷截断：v1 声明 3 个元素但只给 2 个词。
    bytes dp = make_rec(1, {1, 2, 3});
    dp.resize(dp.size() - 4);  // 砍掉最后一个词
    auto r6 = core::parse(dp.data(), dp.size());
    EXPECT(r6.empty() && core::errors().size() == 1 &&
               core::errors()[0] == 4,
           "body truncated code 4");

    // v3 校验字节缺失（载荷完整）。
    bytes dc = make_rec(3, {1, 2});
    dc.pop_back();
    auto r7 = core::parse(dc.data(), dc.size());
    EXPECT(r7.empty() && core::errors().size() == 1 &&
               core::errors()[0] == 4,
           "checksum byte missing code 4");

    // 空输入 / 空指针不崩。
    bytes empty;
    auto r8 = core::parse(empty.data(), empty.size());
    EXPECT(r8.empty() && core::errors().empty(), "empty input");
    auto r9 = core::parse(nullptr, 0);
    EXPECT(r9.empty() && core::errors().empty(), "null input");
  }

  // 6) 连续调用状态不串：5000 次干净调用结果恒定；万字节坏版本风暴后恢复。
  {
    bytes chunk = make_rec(1, {1, 2, 3});
    for (int i = 0; i < 5000; ++i) {
      auto r = core::parse(chunk.data(), chunk.size());
      if (r.size() != 1 || !same_double(r[0], 3.0) ||
          !core::errors().empty()) {
        EXPECT(false, "repeat call stable");
        break;
      }
    }
    bytes bad(10000, 9);
    core::parse(bad.data(), bad.size());
    EXPECT(core::errors().size() == 10000, "10000 bad versions recorded");
    auto clean = core::parse(chunk.data(), chunk.size());
    EXPECT(clean.size() == 1 && clean[0] == 3.0 &&
               core::errors().empty(),
           "clean after error burst resets");
  }

  // 7) 确定性有符号语料：与 oracle 全量 + 逐字节前缀差分。
  {
    std::mt19937 rng(20261210);
    for (int seed = 1; seed <= 12; ++seed) {
      std::mt19937 lr(static_cast<std::uint32_t>(seed) * 7919u);
      bytes d;
      const int nrec = 40 + (seed % 5) * 10;
      for (int i = 0; i < nrec; ++i) {
        const int ver = static_cast<int>(lr() % 3) + 1;
        const int k = static_cast<int>(lr() % 6) + 1;
        std::vector<std::int32_t> vals(k);
        for (std::int32_t& v : vals) {
          std::uint32_t u;
          switch (lr() % 4) {
            case 0: u = lr() % 1000; break;
            case 1: u = 0x80000000u | (lr() % 1000); break;
            case 2: u = 0xFFFFFF00u | (lr() & 0xFFu); break;
            default: u = lr(); break;
          }
          v = static_cast<std::int32_t>(u);
        }
        d = cat_bytes(d, make_rec(ver, vals));
      }
      check_stream_against_oracle(
          d, ("signed-corpus-" + std::to_string(seed)).c_str(), true);
    }
    std::printf("signed differential corpora done\n");
  }

  // 8) 变异流差分 + 20000 条纯随机字节 fuzz：不抛异常且与 oracle 一致。
  {
    for (int t = 0; t < 60; ++t) {
      std::mt19937 mr(1000 + t);
      bytes base;
      for (int i = 0; i < 25; ++i) {
        const int ver = static_cast<int>(mr() % 3) + 1;
        const int k = static_cast<int>(mr() % 5) + 1;
        std::vector<std::int32_t> vals(k);
        for (std::int32_t& v : vals) v = static_cast<std::int32_t>(mr());
        base = cat_bytes(base, make_rec(ver, vals, mr() % 7 == 0));
      }
      bytes d = base;
      const int ops = 1 + static_cast<int>(mr() % 4);
      for (int o = 0; o < ops; ++o) {
        const int kind = static_cast<int>(mr() % 3);
        if (kind == 0 && !d.empty()) {
          const std::size_t p = mr() % d.size();
          d[p] = static_cast<std::uint8_t>(d[p] ^ (1u << (mr() % 8)));
        } else if (kind == 1) {
          const std::size_t p = mr() % (d.size() + 1);
          d.insert(d.begin() + static_cast<std::ptrdiff_t>(p),
                    static_cast<std::uint8_t>(mr()));
        } else if (!d.empty()) {
          d.resize(mr() % (d.size() + 1));
        }
      }
      check_stream_against_oracle(
          d, ("mutated-" + std::to_string(t)).c_str(), d.size() <= 4096);
    }

    std::mt19937 fr(424242);
    for (int t = 0; t < 20000; ++t) {
      const std::size_t len = fr() % 257;
      bytes d(len);
      for (std::uint8_t& b : d) b = static_cast<std::uint8_t>(fr());
      std::vector<double> got;
      bool threw = false;
      try {
        got = core::parse(d.data(), d.size());
      } catch (...) {
        threw = true;
      }
      const OracleResult exp = oracle(d.data(), d.size());
      if (threw || got.size() != exp.vals.size() ||
          core::errors() != exp.errs) {
        std::printf("FAIL fuzz t=%d len=%zu threw=%s\n", t, len,
                    threw ? "yes" : "no");
        ++g_fail;
        if (g_fail > 20) break;
      }
    }
    std::printf("mutated + 20000 random fuzz streams done\n");
  }

  // 9) 内存预算：解析期跟踪堆峰值必须 <= 4096 字节（解析器自身无暂存缓冲，
  //    堆分配只有接口要求返回的结果向量与错误表）。
  {
    const bytes small = make_rec(1, {1, 2, 3, 4});
    const bytes many_recs = [] {
      bytes d;
      std::mt19937 r(5);
      for (int i = 0; i < 64; ++i) {
        d = cat_bytes(d, make_rec(1, {static_cast<std::int32_t>(r() % 100)}));
      }
      return d;
    }();
    std::vector<std::int32_t> two_fifty_six(256, -1);
    two_fifty_six[0] = 9;
    const bytes max_count = make_rec(3, two_fifty_six);

    auto measure_peak = [](const bytes& d, const char* label,
                           std::size_t expect_results) {
      auto warm = core::parse(d.data(), d.size());
      (void)warm;
      memtrack::reset();
      memtrack::g_enabled = true;
      std::size_t peak = 0;
      std::size_t events = 0;
      {
        auto r = core::parse(d.data(), d.size());
        peak = memtrack::g_peak.load();
        events = memtrack::g_events.load();
        EXPECT(r.size() == expect_results && core::errors().empty(),
               "memory measure parse clean");
      }
      memtrack::g_enabled = false;
      memtrack::shutdown();
      std::printf("mem %-10s input=%5zu B  peak tracked live=%5zu B  "
                  "alloc events=%zu (limit 4096)\n",
                  label, d.size(), peak, events);
      EXPECT(peak <= 4096, "peak parser heap <= 4096 bytes");
    };
    measure_peak(small, "4-val", 1);
    measure_peak(many_recs, "64-rec", 64);
    measure_peak(max_count, "256-val", 1);
  }

  // 10) 大规模吞吐与分配形态：>= 1 MiB/s；解析期分配次数只随结果向量
  //     容量增长（O(log 记录数)），不存在逐条记录/逐值的堆分配。
  {
    const std::size_t nrec = 120000;
    bytes big;
    big.reserve(nrec * 20);
    std::mt19937 tr(99);
    for (std::size_t i = 0; i < nrec; ++i) {
      const int ver = static_cast<int>(tr() % 3) + 1;
      const int k = 1 + static_cast<int>(tr() % 6);
      std::vector<std::int32_t> vals(k);
      for (std::int32_t& v : vals) v = static_cast<std::int32_t>(tr());
      const bytes rec = make_rec(ver, vals);
      big.insert(big.end(), rec.begin(), rec.end());
    }
    auto warm = core::parse(big.data(), big.size());
    EXPECT(warm.size() == nrec, "throughput corpus result count");

    double rate = 0.0;
    constexpr int reps = 3;
    auto t0 = std::chrono::steady_clock::now();
    volatile std::size_t sink = 0;
    for (int rep = 0; rep < reps; ++rep) {
      auto r = core::parse(big.data(), big.size());
      sink += r.size();
    }
    const double dt =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - t0)
            .count() /
        reps;
    rate = static_cast<double>(big.size()) / dt;
    std::printf("throughput: %zu bytes (%.2f MiB), %.1f MiB/s, results=%zu\n",
                big.size(), big.size() / 1048576.0, rate / 1048576.0,
                static_cast<std::size_t>(sink));
    EXPECT(rate >= 1024.0 * 1024.0, "throughput >= 1 MiB/s");

    // 跟踪一次大解析的分配事件数。
    memtrack::reset();
    memtrack::g_enabled = true;
    std::size_t events = 0;
    {
      auto r = core::parse(big.data(), big.size());
      events = memtrack::g_events.load();
      EXPECT(r.size() == nrec, "tracked big parse count");
    }
    memtrack::g_enabled = false;
    memtrack::shutdown();
    std::printf("alloc events for %zu records: %zu (vector growth only)\n",
                nrec, events);
    EXPECT(events < 128, "no per-record heap allocations");
  }

  if (g_fail == 0) {
    std::printf("EXTRA CHECK OK\n");
    return 0;
  }
  std::printf("EXTRA CHECK FAILED: %d\n", g_fail);
  return 1;
}
