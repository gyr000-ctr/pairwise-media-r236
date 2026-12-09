#include "core.hpp"

#include <cstdint>
#include <vector>

namespace core {

namespace {

// 每条记录最多容纳的数值个数；超过即视为畸形（错误 1）。
// 上限让长度字段永远无法驱动大额分配，解析全程 O(1) 内部状态。
constexpr std::uint32_t kMaxValues = 1024;

// 每次 parse 调用开始时清空，保证多次调用 / 多版本混排之间状态不串。
std::vector<int> g_errors;

// 各版本的长度字段字节数；0 表示版本不支持。
std::size_t lenWidth(std::uint8_t ver) {
  switch (ver) {
    case 1: return 1;
    case 2: return 2;
    case 3: return 4;
    default: return 0;
  }
}

}  // namespace

// 记录格式（大端长度，小端载荷）：
//   [ver:1][len:w][v0:4][v1:4]...[v(n-1):4]([checksum:1] 仅 v3)
// w = 1/2/4 对应 ver = 1/2/3；checksum = 载荷各字节之和 mod 256。
// 每条记录的统计值：载荷数值按 int32 解释后的绝对值最大值（空载荷为 0）。
std::vector<double> parse(const std::uint8_t* data, std::size_t n) {
  g_errors.clear();
  std::vector<double> out;
  if (data == nullptr || n == 0) return out;

  std::size_t pos = 0;
  while (pos < n) {
    const std::uint8_t ver = data[pos];
    const std::size_t w = lenWidth(ver);
    if (w == 0) {
      // 错误 3：版本号不支持。无法推断记录长度，只吃掉这 1 个字节，
      // 从下一字节重新同步，后续记录照常解析。
      g_errors.push_back(3);
      ++pos;
      continue;
    }

    const std::size_t header = 1 + w;
    if (n - pos < header) {
      g_errors.push_back(4);  // 错误 4：头字段本身被截断
      break;
    }

    std::uint32_t len = 0;
    for (std::size_t k = 0; k < w; ++k)
      len = (len << 8) | static_cast<std::uint32_t>(data[pos + 1 + k]);

    const std::size_t checksum = (ver == 3) ? 1 : 0;
    const std::size_t recSize =
        header + static_cast<std::size_t>(len) * 4 + checksum;

    if (len > kMaxValues) {
      // 错误 1：长度越界。按声明长度跳过整条记录（字节够的话），
      // 继续解析后续记录；剩余字节不足则到此为止。绝不按 len 分配内存。
      g_errors.push_back(1);
      if (n - pos < recSize) break;
      pos += recSize;
      continue;
    }

    if (n - pos < recSize) {
      g_errors.push_back(4);  // 错误 4：记录截断，无法继续
      break;
    }

    const std::uint8_t* base = data + pos + header;
    const std::size_t payload = static_cast<std::size_t>(len) * 4;

    if (ver == 3) {
      std::uint8_t s = 0;
      for (std::size_t k = 0; k < payload; ++k)
        s = static_cast<std::uint8_t>(s + base[k]);
      if (s != base[payload]) {
        // 错误 2：校验不符。记录长度已知，整条跳过后继续。
        g_errors.push_back(2);
        pos += recSize;
        continue;
      }
    }

    // 流式计算绝对值最大值，不缓存载荷，内部状态 O(1)。
    std::uint32_t best = 0;
    for (std::size_t k = 0; k < payload; k += 4) {
      const std::uint32_t u = static_cast<std::uint32_t>(base[k]) |
                              (static_cast<std::uint32_t>(base[k + 1]) << 8) |
                              (static_cast<std::uint32_t>(base[k + 2]) << 16) |
                              (static_cast<std::uint32_t>(base[k + 3]) << 24);
      // 按 int32 取绝对值；|INT32_MIN| = 2^31，用无符号运算避免溢出。
      const std::uint32_t a = (u & 0x80000000u) ? (~u + 1u) : u;
      if (a > best) best = a;
    }
    out.push_back(static_cast<double>(best));
    pos += recSize;
  }
  return out;
}

const std::vector<int>& errors() { return g_errors; }

}  // namespace core
