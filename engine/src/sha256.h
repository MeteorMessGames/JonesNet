// SHA-256 (FIPS 180-4), used to check downloaded updates.
#pragma once
#include <cstdint>
#include <cstddef>
#include <string>

namespace jones {

class Sha256 {
public:
	Sha256();
	void update(const void *data, size_t n);
	std::string hex();   // finishes the hash; call once
private:
	void block(const uint8_t *p);
	uint32_t _h[8];
	uint8_t _buf[64];
	size_t _fill = 0;
	uint64_t _bits = 0;
};

std::string sha256File(const std::string &path);   // "" if the file cannot be read

} // namespace jones
