#include "core.hpp"

#include <cstdint>
#include <vector>

namespace core {

namespace {

// 单条记录允许的最大元素数（任务族协议中的 MaxCount）。
// 长度字段声明的计数超过该值即错误 1；该上界也保证合法记录的帧长有界，
// 解析过程不需要任何随输入规模增长的暂存缓冲。
constexpr std::size_t kMaxCount = 256;

// 错误编号，见 README 规格节。
constexpr int kErrTooLong = 1;
constexpr int kErrChecksum = 2;
constexpr int kErrVersion = 3;
constexpr int kErrTruncated = 4;

// 最近一次 parse 产生的错误表。每次 parse 开始时 clear，
// 保证测试中上千次前缀解析与多次连续调用之间状态不串。
std::vector<int> g_errors;

// 读取 width 字节的大端无符号整数；调用方保证 p 处至少有 width 字节。
std::uint64_t read_be(const std::uint8_t* p, std::size_t width) {
  std::uint64_t value = 0;
  for (std::size_t i = 0; i < width; ++i) {
    value = (value << 8) | static_cast<std::uint64_t>(p[i]);
  }
  return value;
}

// 读取 4 字节小端编码的 32 位字。
std::uint32_t read_le_u32(const std::uint8_t* p) {
  return static_cast<std::uint32_t>(p[0]) |
         (static_cast<std::uint32_t>(p[1]) << 8) |
         (static_cast<std::uint32_t>(p[2]) << 16) |
         (static_cast<std::uint32_t>(p[3]) << 24);
}

}  // namespace

std::vector<double> parse(const std::uint8_t* data, std::size_t n) {
  g_errors.clear();
  std::vector<double> results;

  if (data == nullptr || n == 0) {
    return results;
  }

  std::size_t pos = 0;
  while (pos < n) {
    const std::uint8_t version = data[pos];

    // 版本号不支持：坏版本只占一个字节，登记错误 3 后从下一字节重新同步，
    // 后续记录照常解析。
    if (version < 1 || version > 3) {
      g_errors.push_back(kErrVersion);
      ++pos;
      continue;
    }

    // 版本 1/2/3 的计数字段宽度分别为 1/2/4 字节（大端）。
    const std::size_t count_width =
        (version == 1 ? 1 : (version == 2 ? 2 : 4));
    const std::size_t header_size = 1 + count_width;

    // 版本字节或计数字段本身不完整：尾部无法成帧，登记截断后结束。
    if (n - pos < header_size) {
      g_errors.push_back(kErrTruncated);
      break;
    }

    const std::uint64_t count = read_be(data + pos + 1, count_width);
    const std::uint64_t body_bytes = count * 4ULL;
    const std::uint64_t checksum_bytes = (version == 3 ? 1ULL : 0ULL);
    const std::uint64_t frame_size =
        static_cast<std::uint64_t>(header_size) + body_bytes + checksum_bytes;

    // 计数超过上限：登记错误 1，并按帧声明的完整长度跳过整条坏记录
    // （超长载荷与 v3 校验字节一并丢弃），随后从下一条记录继续。
    // 跳过位置夹到缓冲区末尾：声明帧超出 EOF 时只报错误 1，不追加截断。
    if (count > static_cast<std::uint64_t>(kMaxCount)) {
      g_errors.push_back(kErrTooLong);
      const std::uint64_t frame_end =
          static_cast<std::uint64_t>(pos) + frame_size;
      pos = (frame_end >= static_cast<std::uint64_t>(n))
                ? n
                : static_cast<std::size_t>(frame_end);
      continue;
    }

    // 计数合法，但载荷（或 v3 校验字节）在缓冲区中不完整：记录截断。
    if (frame_size > static_cast<std::uint64_t>(n - pos)) {
      g_errors.push_back(kErrTruncated);
      break;
    }

    const std::uint8_t* body = data + pos + header_size;
    const std::size_t cnt = static_cast<std::size_t>(count);

    // 一遍扫描同时完成 v3 校验和累加与有符号最大值统计，不缓存载荷。
    // 每个 4 字节小端字按 int32 解释：负值（最高位置 1）与正值统一按
    // 数轴比较，全负记录也能取到“最接近 0”的那个最大值。
    std::uint8_t checksum = 0;
    std::int32_t maximum = 0;
    for (std::size_t i = 0; i < cnt; ++i) {
      const std::uint8_t* word = body + i * 4;
      checksum = static_cast<std::uint8_t>(
          static_cast<unsigned>(checksum) + word[0] + word[1] + word[2] +
          word[3]);

      const std::int32_t value =
          static_cast<std::int32_t>(read_le_u32(word));
      if (i == 0 || value > maximum) {
        maximum = value;
      }
    }

    // 版本 3：校验和为载荷全部字节之和模 256，与帧尾字节比较。
    if (version == 3) {
      const std::uint8_t expected = body[cnt * 4];
      if (checksum != expected) {
        // 结构完整但校验不符：拒绝该记录、不产出统计值，整条跳过后继续。
        g_errors.push_back(kErrChecksum);
        pos += static_cast<std::size_t>(frame_size);
        continue;
      }
    }

    // int32 的每个整数都能被 double 精确表示，任意切分前后结果可逐位比较。
    // 空记录（cnt == 0）没有元素，按任务族约定产出 0.0，仍占一个结果位。
    results.push_back(static_cast<double>(maximum));

    pos += static_cast<std::size_t>(frame_size);
  }

  return results;
}

const std::vector<int>& errors() { return g_errors; }

}  // namespace core
