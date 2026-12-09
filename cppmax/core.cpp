#include "core.hpp"

#include <stdexcept>

namespace core {

std::vector<double> parse(const std::uint8_t* data, std::size_t n) {
  (void)data;
  (void)n;
  throw std::logic_error("not implemented");
}

const std::vector<int>& errors() {
  throw std::logic_error("not implemented");
}

}  // namespace core
