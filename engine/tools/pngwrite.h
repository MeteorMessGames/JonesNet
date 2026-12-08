// Minimal PNG writer (RGBA8, stored deflate blocks) shared by the tools.
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <sys/stat.h>
#include <vector>

static inline void makeDir(const std::string &p) {
#ifdef _WIN32
	mkdir(p.c_str());
#else
	mkdir(p.c_str(), 0777);
#endif
}

static uint32_t crcTable[256];   // per translation unit
static inline uint32_t crc32(const uint8_t *d, size_t n, uint32_t c = 0) {
	if (!crcTable[1]) for (uint32_t i = 0; i < 256; i++) { uint32_t x = i; for (int k = 0; k < 8; k++) x = x & 1 ? 0xedb88320u ^ (x >> 1) : x >> 1; crcTable[i] = x; }
	c = ~c;
	for (size_t i = 0; i < n; i++) c = crcTable[(c ^ d[i]) & 255] ^ (c >> 8);
	return ~c;
}

static inline void be32(std::vector<uint8_t> &o, uint32_t v) { for (int i = 3; i >= 0; i--) o.push_back((v >> (8 * i)) & 255); }
static inline void chunk(FILE *f, const char *type, const std::vector<uint8_t> &data) {
	std::vector<uint8_t> b;
	be32(b, (uint32_t)data.size());
	b.insert(b.end(), type, type + 4);
	b.insert(b.end(), data.begin(), data.end());
	uint32_t c = crc32(b.data() + 4, b.size() - 4);
	be32(b, c);
	fwrite(b.data(), 1, b.size(), f);
}

// RGBA8 PNG with stored (uncompressed) deflate blocks; plenty small for 8-bit game art.
static inline bool writePng(const std::string &path, int w, int h, const std::vector<uint8_t> &rgba) {
	if (w <= 0 || h <= 0 || rgba.size() < (size_t)w * h * 4) return false;
	FILE *f = fopen(path.c_str(), "wb");
	if (!f) return false;
	static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
	fwrite(sig, 1, 8, f);
	std::vector<uint8_t> ihdr;
	be32(ihdr, (uint32_t)w); be32(ihdr, (uint32_t)h);
	ihdr.insert(ihdr.end(), {8, 6, 0, 0, 0});
	chunk(f, "IHDR", ihdr);
	std::vector<uint8_t> raw;
	for (int y = 0; y < h; y++) { raw.push_back(0); raw.insert(raw.end(), &rgba[(size_t)y * w * 4], &rgba[(size_t)y * w * 4] + w * 4); }
	std::vector<uint8_t> z{0x78, 0x01};
	for (size_t pos = 0; pos < raw.size();) {
		size_t n = std::min<size_t>(65535, raw.size() - pos);
		z.push_back(pos + n >= raw.size() ? 1 : 0);
		z.push_back(n & 255); z.push_back(n >> 8); z.push_back(~n & 255); z.push_back((~n >> 8) & 255);
		z.insert(z.end(), raw.begin() + pos, raw.begin() + pos + n);
		pos += n;
	}
	uint32_t a = 1, b = 0;
	for (uint8_t c : raw) { a = (a + c) % 65521; b = (b + a) % 65521; }
	be32(z, (b << 16) | a);
	chunk(f, "IDAT", z);
	chunk(f, "IEND", {});
	fclose(f);
	return true;
}

