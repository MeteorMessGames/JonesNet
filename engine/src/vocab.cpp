#include "vocab.h"

namespace jones {

static uint16_t rd16(const std::vector<uint8_t> &d, size_t p) { return (uint16_t)(d[p] | (d[p + 1] << 8)); }

bool parseSelectorNames(const std::vector<uint8_t> &d, std::vector<std::string> &out) {
	out.clear();
	if (d.size() < 4) return false;
	size_t n = (size_t)rd16(d, 0) + 1;
	if (d.size() < 2 + 2 * n) return false;
	for (size_t i = 0; i < n; i++) {
		size_t o = rd16(d, 2 + 2 * i);
		if (o + 2 > d.size()) return false;
		size_t len = rd16(d, o);
		if (o + 2 + len > d.size()) return false;
		out.emplace_back((const char *)&d[o + 2], len);
	}
	return true;
}

bool parseKernelNames(const std::vector<uint8_t> &d, std::vector<std::string> &out) {
	out.clear();
	size_t start = 0;
	for (size_t i = 0; i < d.size(); i++) {
		if (d[i] == 0) {
			out.emplace_back((const char *)&d[start], i - start);
			start = i + 1;
		}
	}
	return !out.empty();
}

} // namespace jones
