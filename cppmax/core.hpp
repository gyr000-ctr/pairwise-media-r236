#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace core {

// 解析一段连续记录，返回每条记录的统计值；错误编号见 README 规格节。
std::vector<double> parse(const std::uint8_t* data, std::size_t n);

// 返回上次 parse 产生的错误编号。
const std::vector<int>& errors();

}  // namespace core
