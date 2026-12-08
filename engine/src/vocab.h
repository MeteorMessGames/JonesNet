// SCI vocabulary resources: selector names (vocab 997) and kernel function names (vocab 999).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace jones {

// vocab 997: u16 count-1, then (count) u16 offsets to length-prefixed strings.
bool parseSelectorNames(const std::vector<uint8_t> &data, std::vector<std::string> &out);
// vocab 999: NUL-separated names in kernel call order.
bool parseKernelNames(const std::vector<uint8_t> &data, std::vector<std::string> &out);

} // namespace jones
