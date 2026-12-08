// assetexport <game folder> <output folder>: writes every background, sprite and font of a game as PNG files.
// The output is for personal viewing/modding of your own copy; do not redistribute it.
//   backgrounds/pic_NNN.png          320x200 pictures with their embedded palette
//   sprites/view_NNN/loop_L_cel_C.png  each view cel, transparent where the cel's clear color is
//   fonts/font_NNN.png               glyph sheet (white on black)
//   palettes/pal_NNN.png             16x16 swatch grid
#include "gfx.h"
#include "resource.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include "pngwrite.h"
#include <vector>

using namespace jones;

static std::string num(int n, int width = 3) { char b[32]; snprintf(b, sizeof b, "%0*d", width, n); return b; }

int main(int argc, char **argv) {
	if (argc < 3) { fprintf(stderr, "usage: %s <game folder> <output folder>\n", argv[0]); return 2; }
	ResourceManager rm;
	if (!rm.open(argv[1])) { fprintf(stderr, "%s\n", rm.error().c_str()); return 1; }
	std::string out = argv[2];
	makeDir(out);
	for (const char *d : {"backgrounds", "sprites", "fonts", "palettes"}) makeDir(out + "/" + d);

	// A fallback palette for views and pictures that carry none: the first palette resource, else gray.
	Palette fallback;
	for (int i = 0; i < 256; i++) fallback.r[i] = fallback.g[i] = fallback.b[i] = (uint8_t)i;
	for (auto &e : rm.entries()) if (e.type == (uint8_t)ResType::Palette) {
		std::vector<uint8_t> d; Palette p;
		if (rm.read(e, d) && parsePalette(d, p)) { fallback = p; break; }
	}

	int pics = 0, cels = 0, views = 0, fonts = 0, pals = 0, failed = 0;
	for (auto &e : rm.entries()) {
		std::vector<uint8_t> d; std::string err;
		if (e.type != (uint8_t)ResType::Pic && e.type != (uint8_t)ResType::View && e.type != (uint8_t)ResType::Font && e.type != (uint8_t)ResType::Palette) continue;
		if (!rm.read(e, d, &err)) { failed++; continue; }
		if (e.type == (uint8_t)ResType::Pic) {
			Picture p;
			if (!drawPicture(d, p, &err)) { failed++; continue; }
			const Palette &pal = p.hasPalette ? p.palette : fallback;
			std::vector<uint8_t> rgba((size_t)kScreenW * kScreenH * 4);
			for (int i = 0; i < kScreenW * kScreenH; i++) {
				uint8_t c = p.visual[i];
				rgba[i * 4] = pal.r[c]; rgba[i * 4 + 1] = pal.g[c]; rgba[i * 4 + 2] = pal.b[c]; rgba[i * 4 + 3] = 255;
			}
			if (writePng(out + "/backgrounds/pic_" + num(e.number) + ".png", kScreenW, kScreenH, rgba)) pics++;
		} else if (e.type == (uint8_t)ResType::View) {
			View v;
			if (!parseView(d, v, &err)) { failed++; continue; }
			const Palette &pal = v.hasPalette ? v.palette : fallback;
			std::string dir = out + "/sprites/view_" + num(e.number);
			makeDir(dir);
			for (size_t l = 0; l < v.loops.size(); l++)
				for (size_t c = 0; c < v.loops[l].cels.size(); c++) {
					const Cel &cel = v.loops[l].cels[c];
					std::vector<uint8_t> rgba((size_t)cel.w * cel.h * 4);
					for (int i = 0; i < cel.w * cel.h; i++) {
						uint8_t px = cel.px[i];
						rgba[i * 4] = pal.r[px]; rgba[i * 4 + 1] = pal.g[px]; rgba[i * 4 + 2] = pal.b[px];
						rgba[i * 4 + 3] = px == cel.clear ? 0 : 255;
					}
					if (writePng(dir + "/loop_" + num((int)l, 2) + "_cel_" + num((int)c, 2) + ".png", cel.w, cel.h, rgba)) cels++;
				}
			views++;
		} else if (e.type == (uint8_t)ResType::Font) {
			auto rd = [&](size_t p) { return p + 1 < d.size() ? d[p] | (d[p + 1] << 8) : 0; };
			int first = rd(0), count = rd(2), height = rd(4);
			if (count <= 0 || height <= 0 || count > 512) { failed++; continue; }
			int cols = 16, cell = 0;
			std::vector<std::vector<uint8_t>> glyphs; std::vector<int> gw, gh;
			for (int i = 0; i < count; i++) {
				size_t o = rd(6 + 2 * i);
				int w = 0, h = 0;
				std::vector<uint8_t> bits;
				if (o + 2 <= d.size()) {
					w = d[o]; h = d[o + 1];
					size_t stride = (w + 7) / 8, n = stride * h;
					if (o + 2 + n <= d.size()) { bits.assign(d.begin() + o + 2, d.begin() + o + 2 + n); }
					else { w = h = 0; }
				}
				glyphs.push_back(bits); gw.push_back(w); gh.push_back(h);
				cell = std::max(cell, std::max(w, h));
			}
			cell += 2;
			int rows = (count + cols - 1) / cols, W = cols * cell, H = rows * cell;
			std::vector<uint8_t> rgba((size_t)W * H * 4, 0);
			for (size_t i = 3; i < rgba.size(); i += 4) rgba[i] = 255;
			for (int i = 0; i < count; i++) {
				int stride = (gw[i] + 7) / 8;
				for (int y = 0; y < gh[i]; y++)
					for (int x = 0; x < gw[i]; x++)
						if (glyphs[i][(size_t)y * stride + x / 8] & (0x80 >> (x % 8))) {
							size_t px = (((size_t)(i / cols) * cell + 1 + y) * W + (size_t)(i % cols) * cell + 1 + x) * 4;
							rgba[px] = rgba[px + 1] = rgba[px + 2] = 255;
						}
			}
			(void)first;
			if (writePng(out + "/fonts/font_" + num(e.number) + ".png", W, H, rgba)) fonts++;
		} else {
			Palette p;
			if (!parsePalette(d, p)) { failed++; continue; }
			std::vector<uint8_t> rgba(16 * 16 * 16 * 16 * 4);
			for (int y = 0; y < 256; y++) for (int x = 0; x < 256; x++) {
				int c = (y / 16) * 16 + x / 16;
				size_t px = ((size_t)y * 256 + x) * 4;
				rgba[px] = p.r[c]; rgba[px + 1] = p.g[c]; rgba[px + 2] = p.b[c]; rgba[px + 3] = 255;
			}
			if (writePng(out + "/palettes/pal_" + num(e.number) + ".png", 256, 256, rgba)) pals++;
		}
	}
	printf("exported %d backgrounds, %d sprite cels from %d views, %d fonts, %d palettes (%d resources could not be decoded)\n", pics, cels, views, fonts, pals, failed);
	return 0;
}
