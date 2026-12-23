#include "skin.h"
#include "gfx.h"
#include "log.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace jones {
namespace {

bool readRes(ResourceManager &rm, const char *type, int num, std::vector<uint8_t> &d) {
	for (auto &x : rm.entries())
		if (x.number == num && !strcmp(resTypeName(x.type), type)) { std::string err; return rm.read(x, d, &err); }
	return false;
}

uint32_t argb(const Palette &p, uint8_t i) { return 0xff000000u | (uint32_t)p.r[i] << 16 | (uint32_t)p.g[i] << 8 | p.b[i]; }

} // namespace

bool loadSkin(ResourceManager &rm, SdlFrontend &fe) {
	std::vector<uint8_t> d;
	SkinImage board, av[4];
	if (!readRes(rm, "pic", 11, d)) return false;
	Picture pic;
	if (!drawPicture(d, pic) || !pic.hasPalette) return false;
	board.w = kScreenW; board.h = kScreenH;
	for (uint8_t px : pic.visual) board.argb.push_back(argb(pic.palette, px));
	static const int kFigureViews[4] = {282, 286, 292, 296};   // the four characters in their select-screen outfits, on their tinted backdrops
	for (int i = 0; i < 4; i++) {
		View v;
		if (!readRes(rm, "view", kFigureViews[i], d) || !parseView(d, v) || v.loops.empty() || v.loops[0].cels.empty() || !v.hasPalette) return false;
		const Cel &c = v.loops[0].cels[0];
		av[i].w = c.w; av[i].h = c.h;
		for (uint8_t px : c.px) av[i].argb.push_back(px == c.clear ? 0u : argb(v.palette, px));
	}
	fe.setSkin(board, av);
	// The online game-over screen's art: the title logo from the opening picture (pic 0, its box and shadow, the pink
	// backdrop cut out), Jones leaping from the win scene (view 609 loop 2 cel 0) and its five star colours (loop 1).
	{
		SkinImage logo, jones, stars[5];
		Picture p0;
		if (readRes(rm, "pic", 0, d) && drawPicture(d, p0) && p0.hasPalette) {
			const int lx = 79, ly = 55, lw = 167, lh = 105;
			logo.w = lw; logo.h = lh;
			for (int y = 0; y < lh; y++) for (int x = 0; x < lw; x++) {
				uint32_t c = argb(p0.palette, p0.visual[(size_t)(ly + y) * kScreenW + lx + x]);
				int r = c >> 16 & 255, g = c >> 8 & 255, b = c & 255;
				logo.argb.push_back(std::abs(r - 243) + std::abs(g - 195) + std::abs(b - 227) < 40 ? 0u : c);
			}
		}
		View v;
		if (readRes(rm, "view", 609, d) && parseView(d, v) && v.loops.size() > 2 && !v.loops[2].cels.empty() && v.loops[1].cels.size() >= 5) {
			const Palette &pal = v.hasPalette ? v.palette : p0.palette;
			auto cut = [&](const Cel &c, SkinImage &o) { o.w = c.w; o.h = c.h; for (uint8_t px : c.px) o.argb.push_back(px == c.clear ? 0u : argb(pal, px)); };
			cut(v.loops[2].cels[0], jones);
			for (int i = 0; i < 5; i++) cut(v.loops[1].cels[i], stars[i]);
		}
		if (logo.w && jones.w) fe.setGameOverArt(logo, jones, stars);
	}
	// The computer from Socket City's item list (view 708, loop 1, cel 8): background cut out, then Scale2x three times and a smooth resample so that
	// the smooth scaling used on screen has clean edges to work with.
	{
		View v;
		if (readRes(rm, "view", 708, d) && parseView(d, v) && v.hasPalette && v.loops.size() > 1 && v.loops[1].cels.size() > 8) {
			const Cel &c = v.loops[1].cels[8];
			const int w = c.w, h = c.h;
			if (w > 8 && h > 8) {
				std::vector<uint32_t> px((size_t)w * h);
				for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) px[(size_t)y * w + x] = argb(v.palette, c.px[(size_t)y * c.w + x]);
				const uint32_t frameC = px[0];   // the picture has a 1px frame in this colour round its rounded-corner backdrop
				const uint32_t bg = px[(size_t)(h / 2) * w + 2];
				auto isBg = [&](uint32_t a) { for (int s = 0; s < 24; s += 8) if (std::abs((int)(a >> s & 255) - (int)(bg >> s & 255)) > 14) return false; return true; };
				std::vector<int> stack;
				std::vector<char> seen((size_t)w * h, 0), done((size_t)w * h, 0);
				for (int i = 0; i < w * h; i++) {
					int x = i % w, y = i / w;
					bool ring = x < 2 || y < 2 || x > w - 3 || y > h - 3;
					if (ring && px[i] == frameC) { px[i] = 0; seen[i] = 1; stack.push_back(i); }
				}
				while (!stack.empty()) {
					int i = stack.back(); stack.pop_back();
					if (done[i]) continue;
					done[i] = 1;
					if (!seen[i]) { if (!isBg(px[i])) continue; seen[i] = 1; px[i] = 0; }
					int x = i % w, y = i / w;
					if (x > 0) stack.push_back(i - 1);
					if (x < w - 1) stack.push_back(i + 1);
					if (y > 0) stack.push_back(i - w);
					if (y < h - 1) stack.push_back(i + w);
				}
				for (int pass = 0; pass < 2; pass++) {   // the pale fringe where the backdrop was dithered into the edge
					std::vector<int> kill;
					for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
						int i = y * w + x;
						if (!px[i]) continue;
						bool nb = (x > 0 && !px[i - 1]) || (x < w - 1 && !px[i + 1]) || (y > 0 && !px[i - w]) || (y < h - 1 && !px[i + w]);
						if (!nb) continue;
						int d = 0;
						for (int s = 0; s < 24; s += 8) d = std::max(d, std::abs((int)(px[i] >> s & 255) - (int)(bg >> s & 255)));
						if (d <= 40) kill.push_back(i);
					}
					for (int i : kill) px[i] = 0;
				}
				SkinImage comp; comp.w = w; comp.h = h; comp.argb = px;
				const bool sharp = !getenv("JONES_SMOOTH_COMPUTER");   // user: the smoothed one looked too blurry; shown as the game's own pixels
				if (sharp) { fe.setComputer(comp, false); return true; }
				for (int pass = 0; pass < 3; pass++) {   // Scale2x
					SkinImage o; o.w = comp.w * 2; o.h = comp.h * 2; o.argb.resize((size_t)o.w * o.h);
					auto g = [&](int x, int y) { x = std::min(std::max(x, 0), comp.w - 1); y = std::min(std::max(y, 0), comp.h - 1); return comp.argb[(size_t)y * comp.w + x]; };
					for (int y = 0; y < comp.h; y++) for (int x = 0; x < comp.w; x++) {
						uint32_t P = g(x, y), A = g(x, y - 1), B = g(x + 1, y), C = g(x - 1, y), D = g(x, y + 1);
						uint32_t p1 = P, p2 = P, p3 = P, p4 = P;
						if (C == A && C != D && A != B) p1 = A;
						if (A == B && A != C && B != D) p2 = B;
						if (D == C && D != B && C != A) p3 = C;
						if (B == D && B != A && D != C) p4 = D;
						o.argb[(size_t)(2 * y) * o.w + 2 * x] = p1; o.argb[(size_t)(2 * y) * o.w + 2 * x + 1] = p2;
						o.argb[(size_t)(2 * y + 1) * o.w + 2 * x] = p3; o.argb[(size_t)(2 * y + 1) * o.w + 2 * x + 1] = p4;
					}
					comp = std::move(o);
				}
				// Smooth resample (Catmull-Rom on premultiplied colour) to twice the size it is shown at, so the edges are clean.
				{
					const int dw = (int)(comp.w * 880.f / comp.h / 1.0f), dh = 880;
					SkinImage o; o.w = dw; o.h = dh; o.argb.resize((size_t)dw * dh);
					auto tap = [&](int x, int y, float *c) {
						x = std::min(std::max(x, 0), comp.w - 1); y = std::min(std::max(y, 0), comp.h - 1);
						uint32_t p = comp.argb[(size_t)y * comp.w + x];
						float a = (p >> 24) / 255.f;
						c[0] = (p >> 16 & 255) * a; c[1] = (p >> 8 & 255) * a; c[2] = (p & 255) * a; c[3] = a * 255.f;
					};
					auto wgt = [](float t) { t = std::fabs(t); return t < 1 ? 1.5f * t * t * t - 2.5f * t * t + 1 : t < 2 ? -0.5f * t * t * t + 2.5f * t * t - 4 * t + 2 : 0.f; };
					for (int y = 0; y < dh; y++) {
						float fy = (y + 0.5f) * comp.h / dh - 0.5f; int y0 = (int)std::floor(fy);
						for (int x = 0; x < dw; x++) {
							float fx = (x + 0.5f) * comp.w / dw - 0.5f; int x0 = (int)std::floor(fx);
							float acc[4] = {0, 0, 0, 0}, ws = 0;
							for (int j = -1; j <= 2; j++) for (int i = -1; i <= 2; i++) {
								float w = wgt(fx - (x0 + i)) * wgt(fy - (y0 + j)); float c[4];
								tap(x0 + i, y0 + j, c);
								for (int k = 0; k < 4; k++) acc[k] += c[k] * w;
								ws += w;
							}
							float al = std::min(std::max(acc[3] / ws, 0.f), 255.f);
							uint32_t r = 0, g = 0, b = 0;
							if (al > 0.5f) {
								float inv = 255.f / al;
								r = (uint32_t)std::min(255.f, std::max(0.f, acc[0] / ws * inv)); g = (uint32_t)std::min(255.f, std::max(0.f, acc[1] / ws * inv)); b = (uint32_t)std::min(255.f, std::max(0.f, acc[2] / ws * inv));
							}
							o.argb[(size_t)y * dw + x] = (uint32_t)al << 24 | r << 16 | g << 8 | b;
						}
					}
					comp = std::move(o);
				}
				fe.setComputer(comp, true);
			}
		}
	}
	LOGI("skin: board and %d characters loaded", 4);
	return true;
}

} // namespace jones
