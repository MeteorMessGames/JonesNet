#include "gfx.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <map>

namespace jones {

static uint16_t u16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

size_t parsePaletteBlock(const uint8_t *p, size_t n, Palette &out) {
	if (n < 4 + 256 * 4) return 0;
	for (int i = 0; i < 256; i++) {
		const uint8_t *e = p + 4 + i * 4;
		out.used[i] = e[0] != 0;
		out.r[i] = e[1]; out.g[i] = e[2]; out.b[i] = e[3];
	}
	return 4 + 256 * 4;
}

bool parsePalette(const std::vector<uint8_t> &d, Palette &out) {
	return parsePaletteBlock(d.data() + 256, d.size() >= 256 ? d.size() - 256 : 0, out) != 0;
}

// --- RLE cel (SCI1 layout): header w,h (u16), displaceX (s8), displaceY (u8), clear key, pad; data at +8 ---
static bool decodeCel(const uint8_t *d, size_t n, Cel &c) {
	if (n < 8) return false;
	c.w = u16(d); c.h = u16(d + 2);
	c.dx = (int8_t)d[4]; c.dy = d[5];
	c.clear = d[6];
	if (c.w <= 0 || c.h <= 0 || c.w > 640 || c.h > 480) return false;
	c.px.assign((size_t)c.w * c.h, c.clear);
	size_t pos = 8, o = 0, total = c.px.size();
	while (o < total && pos < n) {
		uint8_t b = d[pos++];
		if (b & 0x80) {
			int cnt = b & 0x3f;
			uint8_t col = c.clear;
			if (!(b & 0x40)) { if (pos >= n) break; col = d[pos++]; }
			for (int i = 0; i < cnt && o < total; i++) c.px[o++] = col;
		} else {
			for (int i = 0; i < (int)b && o < total && pos < n; i++) c.px[o++] = d[pos++];
		}
	}
	return true;
}

bool parseView(const std::vector<uint8_t> &d, View &v, std::string *err) {
	auto fail = [&](const char *m) { if (err) *err = m; return false; };
	if (d.size() < 8) return fail("view too short");
	int loops = d[0];
	uint16_t mirrorBits = u16(&d[2]);
	uint16_t palOff = u16(&d[6]);
	if (d.size() < 8 + (size_t)loops * 2) return fail("loop table out of range");
	v.loops.assign(loops, Loop());
	for (int l = 0; l < loops; l++) {
		size_t lo = u16(&d[8 + l * 2]);
		if (lo + 4 > d.size()) return fail("loop header out of range");
		int cels = d[lo];
		v.loops[l].altLoop = (int8_t)d[lo + 2];
		v.loops[l].mirror = (mirrorBits >> l) & 1;
		if (lo + 4 + (size_t)cels * 2 > d.size()) return fail("cel table out of range");
		v.loops[l].cels.assign(cels, Cel());
		for (int c = 0; c < cels; c++) {
			size_t co = u16(&d[lo + 4 + c * 2]);
			if (co >= d.size() || !decodeCel(&d[co], d.size() - co, v.loops[l].cels[c])) return fail("bad cel");
		}
	}
	if (palOff && palOff + 256 < d.size()) v.hasPalette = parsePaletteBlock(&d[palOff + 256], d.size() - palOff - 256, v.palette) != 0;
	return true;
}

// --- vector pictures ---
namespace {

// Round brush shapes, from the interpreter: row s holds 2s+1 masks, one per brush row. Column c of the
// (2s+2)-wide box is bit 14 - 2s + c (the box's left column is the lowest bit used).
const uint16_t kBrushRows[8][15] = {
	{0x4000},
	{0x2000, 0x7000, 0x2000},
	{0x3800, 0x7c00, 0x7c00, 0x7c00, 0x3800},
	{0x1c00, 0x3e00, 0x7f00, 0x7f00, 0x7f00, 0x3e00, 0x1c00},
	{0x0e00, 0x3f80, 0x7fc0, 0x7fc0, 0x7fc0, 0x7fc0, 0x7fc0, 0x3f80, 0x0e00},
	{0x0700, 0x1fc0, 0x3fe0, 0x3fe0, 0x7ff0, 0x7ff0, 0x7ff0, 0x3fe0, 0x3fe0, 0x1fc0, 0x0f80},
	{0x07c0, 0x1ff0, 0x3ff8, 0x3ff8, 0x7ffc, 0x7ffc, 0x7ffc, 0x7ffc, 0x7ffc, 0x3ff8, 0x3ff8, 0x1ff0, 0x07c0},
	{0x03e0, 0x0ff8, 0x1ffc, 0x3ffe, 0x3ffe, 0x7fff, 0x7fff, 0x7fff, 0x7fff, 0x7fff, 0x3ffe, 0x3ffe, 0x1ffc, 0x0ff8, 0x03e0},
};

struct Painter {
	Picture &pic;
	bool visOn = false, priOn = false, ctlOn = false;
	uint8_t visCol = 0, priCol = 0, ctlCol = 0;
	int patSize = 0, patFlags = 0;
	explicit Painter(Picture &p) : pic(p) {}

	void plot(int x, int y) {
		if (x < 0 || y < 0 || x >= kScreenW || y >= kScreenH) return;
		size_t i = (size_t)y * kScreenW + x;
		if (visOn) pic.visual[i] = visCol;
		if (priOn) pic.priority[i] = priCol;
		if (ctlOn) pic.control[i] = ctlCol;
	}
	void line(int x0, int y0, int x1, int y1) {
		int dx = std::abs(x1 - x0), dy = -std::abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx + dy;
		for (;;) {
			plot(x0, y0);
			if (x0 == x1 && y0 == y1) break;
			int e2 = 2 * err;
			if (e2 >= dy) { err += dy; x0 += sx; }
			if (e2 <= dx) { err += dx; y0 += sy; }
		}
	}
	// Pixel at a linear screen offset (the interpreter writes rows into one buffer, so a brush poking past the
	// right edge comes out at the left of the next row).
	void plotAt(int o) { if (o >= 0 && o < kScreenW * kScreenH) plot(o % kScreenW, o / kScreenW); }
	// Pattern of size s at (x, y): a box 2s+2 wide and 2s+1 tall, kept inside the screen; round unless flag 0x10;
	// textured with flag 0x20, using a shift register seeded from the texture byte.
	void brush(int x, int y, int texture) {
		int s = patSize, w = 2 * s + 1;
		int x0 = std::min(std::max(x - s, 0), kScreenW - w);
		int y0 = std::min(std::max(y - s, 0), kScreenH - w);
		bool rect = patFlags & 0x10, textured = patFlags & 0x20;
		unsigned lfsr = (texture | 1) & 0xff;
		auto next = [&] {   // true when this pixel is painted
			bool carry = lfsr & 1;
			lfsr >>= 1;
			if (carry) lfsr ^= 0xb8;
			return !(lfsr & 1) && (lfsr & 2);
		};
		for (int j = 0; j < w; j++) {
			int row = (y0 + j) * kScreenW;
			uint16_t mask = kBrushRows[s][j];
			if (!rect && !textured) {
				// solid circle: the span is placed from the empty columns on the left and the run of set bits
				int bit = 15 - w, right = x0 + w - 1;
				while (bit < 16 && !(mask & (1u << bit))) { bit++; right--; }
				int left = right;
				for (bit++; bit < 16 && (mask & (1u << bit)); bit++) left--;
				for (int i = left; i <= right; i++) plotAt(row + i);
				continue;
			}
			for (int c = 0; c <= w; c++) {
				if (!rect && !(mask & (1u << (15 - w + c)))) continue;   // the texture only advances inside the circle
				if (!textured || next()) plotAt(row + x0 + c);
			}
		}
	}
	bool fillable(int x, int y) const {
		size_t i = (size_t)y * kScreenW + x;
		if (visOn) return pic.visual[i] == 255;
		if (priOn) return pic.priority[i] == 0;
		return pic.control[i] == 0;
	}
	void fill(int x, int y) {
		if (x < 0 || y < 0 || x >= kScreenW || y >= kScreenH || !fillable(x, y)) return;
		// painting must change the tested plane, otherwise the fill would never terminate
		if (visOn ? visCol == 255 : priOn ? priCol == 0 : ctlCol == 0) return;
		std::vector<std::pair<int, int>> st{{x, y}};
		while (!st.empty()) {
			auto [cx, cy] = st.back(); st.pop_back();
			if (cy < 0 || cy >= kScreenH || !fillable(std::max(cx, 0) % kScreenW, cy) || cx < 0 || cx >= kScreenW) continue;
			int l = cx, r = cx;
			while (l > 0 && fillable(l - 1, cy)) l--;
			while (r < kScreenW - 1 && fillable(r + 1, cy)) r++;
			for (int i = l; i <= r; i++) plot(i, cy);
			for (int dy : {-1, 1}) {
				int yy = cy + dy;
				if (yy < 0 || yy >= kScreenH) continue;
				bool in = false;
				for (int i = l; i <= r; i++) {
					bool f = fillable(i, yy);
					if (f && !in) st.push_back({i, yy});
					in = f;
				}
			}
		}
	}
};

struct Reader {
	const uint8_t *d; size_t n, p = 0;
	bool eof() const { return p >= n; }
	int peek() const { return p < n ? d[p] : 0xff; }
	int u8() { return p < n ? d[p++] : 0xff; }
	void abs(int &x, int &y) { int a = u8(), b = u8(), c = u8(); x = ((a & 0xf0) << 4) | b; y = ((a & 0x0f) << 8) | c; }
};

} // namespace

bool drawPicture(const std::vector<uint8_t> &d, Picture &pic, std::string *err) {
	Painter pt(pic);
	Reader r{d.data(), d.size()};
	std::map<int, int> hist;
	auto fail = [&](const std::string &m) { if (err) *err = m; return false; };
	auto fx = [&](int v) { return v; };
	while (!r.eof()) {
		int op = r.u8();
		hist[op]++;
		switch (op) {
		case 0xff: goto done;
		case 0xf0: pt.visCol = r.u8(); pt.visOn = true; break;
		case 0xf1: pt.visOn = false; break;
		case 0xf2: pt.priCol = r.u8() & 15; pt.priOn = true; break;
		case 0xf3: pt.priOn = false; break;
		case 0xfb: pt.ctlCol = r.u8() & 15; pt.ctlOn = true; break;
		case 0xfc: pt.ctlOn = false; break;
		case 0xf9: pt.patFlags = r.u8(); pt.patSize = pt.patFlags & 7; break;
		case 0xf6: { // long lines
			int x, y, x2, y2;
			r.abs(x, y);
			while (r.peek() < 0xf0 && !r.eof()) { r.abs(x2, y2); pt.line(fx(x), y, fx(x2), y2); x = x2; y = y2; }
			break;
		}
		case 0xf5: { // medium lines
			int x, y;
			r.abs(x, y);
			while (r.peek() < 0xf0) {
				int dy = (int8_t)r.u8(), dx = (int8_t)r.u8(); // dy: sign bit + 7 magnitude bits
				int ady = (dy & 0x80) ? -(dy & 0x7f) : dy;
				int nx = x + dx, ny = y + ady;
				pt.line(x, y, nx, ny); x = nx; y = ny;
			}
			break;
		}
		case 0xf7: { // short lines
			int x, y;
			r.abs(x, y);
			while (r.peek() < 0xf0) {
				int b = r.u8();
				int dx = (b >> 4) & 7, dy = b & 7;
				if (b & 0x80) dx = -dx;
				if (b & 0x08) dy = -dy;
				int nx = x + dx, ny = y + dy;
				pt.line(x, y, nx, ny); x = nx; y = ny;
			}
			break;
		}
		case 0xf8: { // fill
			while (r.peek() < 0xf0) { int x, y; r.abs(x, y); pt.fill(x, y); }
			break;
		}
		case 0xfa: case 0xfd: case 0xf4: { // brushes
			int x = 0, y = 0;
			bool first = true;
			while (r.peek() < 0xf0) {
				int texture = 0;   // read only for textured patterns of non-zero size
				if ((pt.patFlags & 0x20) && (pt.patFlags & 7)) texture = r.u8();
				if (op == 0xfa) { r.abs(x, y); }
				else if (first) { r.abs(x, y); }
				else {
					int b = r.u8();
					if (op == 0xfd) { int dy = (int8_t)b; int ady = (dy & 0x80) ? -(dy & 0x7f) : dy; int dx = (int8_t)r.u8(); x += dx; y += ady; }
					else { int dx = (b >> 4) & 7, dy = b & 7; if (b & 0x80) dx = -dx; if (b & 0x08) dy = -dy; x += dx; y += dy; }
				}
				first = false;
				pt.brush(x, y, texture);
			}
			break;
		}
		case 0xfe: {
			int sub = r.u8();
			hist[0x100 + sub]++;
			if (sub == 0x02) { // palette: 256-byte remap, then a palette block
				if (r.p + 256 + 4 + 1024 > r.n) return fail("palette past end");
				r.p += 256;
				size_t used = parsePaletteBlock(d.data() + r.p, r.n - r.p, pic.palette);
				pic.hasPalette = used != 0;
				r.p += used;
			} else if (sub == 0x03 || sub == 0x04) { // priority bands
				if (sub == 0x03) { int a = r.u8() | (r.u8() << 8), b = r.u8() | (r.u8() << 8); for (int i = 0; i < 15; i++) pic.priBands[i] = a + (b - a) * i / 14; }
				else { for (int i = 0; i < 15; i++) pic.priBands[i] = r.u8() | (r.u8() << 8); }
			} else if (sub == 0x01) { // embedded cel
				int x, y; r.abs(x, y);
				int size = r.u8() | (r.u8() << 8);
				if (r.p + size > r.n) return fail("embedded cel past end");
				Cel c;
				if (!decodeCel(d.data() + r.p, (size_t)size, c)) return fail("bad embedded cel");
				for (int j = 0; j < c.h; j++)
					for (int i = 0; i < c.w; i++) {
						uint8_t v = c.px[(size_t)j * c.w + i];
						int sx = x - c.dx + i, sy = y - c.dy + j;
						if (v == c.clear || sx < 0 || sy < 0 || sx >= kScreenW || sy >= kScreenH) continue;
						pic.visual[(size_t)sy * kScreenW + sx] = v;
					}
				r.p += size;
			} else return fail("unknown extended pic opcode fe " + std::to_string(sub) + " at " + std::to_string(r.p));
			break;
		}
		default:
			return fail("unknown pic opcode " + std::to_string(op) + " at " + std::to_string(r.p - 1));
		}
	}
done:
	for (auto &h : hist) { char b[32]; snprintf(b, sizeof b, "%02x:%d ", h.first, h.second); pic.log += b; }
	return true;
}

} // namespace jones
