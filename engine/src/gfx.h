// Graphics resource decoders (SCI1 VGA): palettes, views and vector pictures.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace jones {

struct Palette {
	uint8_t r[256] = {}, g[256] = {}, b[256] = {};
	bool used[256] = {};
};

struct Cel {
	int w = 0, h = 0;
	int dx = 0, dy = 0;       // displacement: the cel is drawn at (x - dx, y - dy)
	uint8_t clear = 0xff;     // transparent color index
	std::vector<uint8_t> px;  // w*h palette indices
};
struct Loop {
	std::vector<Cel> cels;
	int altLoop = 0;
	bool mirror = false;
};
struct View {
	std::vector<Loop> loops;
	bool hasPalette = false;
	Palette palette;
};

// 4-byte header plus 256 entries of {used, r, g, b}; `p` points at the header. Returns bytes consumed or 0.
size_t parsePaletteBlock(const uint8_t *p, size_t n, Palette &out);
bool parsePalette(const std::vector<uint8_t> &d, Palette &out);   // palette resource
bool parseView(const std::vector<uint8_t> &d, View &out, std::string *err = nullptr);

constexpr int kScreenW = 320, kScreenH = 200;

// Result of drawing a picture resource: three planes.
struct Picture {
	std::vector<uint8_t> visual, priority, control;
	Palette palette;
	bool hasPalette = false;
	int priBands[15] = {};    // y where each priority band starts
	std::string log;          // opcode histogram, for diagnostics
	Picture() : visual(kScreenW * kScreenH, 255), priority(kScreenW * kScreenH, 0), control(kScreenW * kScreenH, 0) {}
};
bool drawPicture(const std::vector<uint8_t> &d, Picture &out, std::string *err = nullptr);

} // namespace jones
