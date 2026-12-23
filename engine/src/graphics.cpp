#include "graphics.h"
#include <algorithm>
#include <cstring>
#include <cstdio>
#include <cstdlib>

namespace jones {

Graphics::Graphics(const ResourceManager &rm) : _rm(rm) {
	size_t n = (size_t)kScreenW * kScreenH;
	screen.assign(n, 0); bg.assign(n, 0); bgPri.assign(n, 0); bgCtl.assign(n, 0); pri.assign(n, 0);
	for (int i = 0; i < 256; i++) pal.r[i] = pal.g[i] = pal.b[i] = (uint8_t)i;
	// Before any picture loads, the first 16 entries are the standard EGA colors (windows use them).
	static const uint8_t ega[16][3] = {{0,0,0},{0,0,170},{0,170,0},{0,170,170},{170,0,0},{170,0,170},{170,85,0},{170,170,170},
	                                    {85,85,85},{85,85,255},{85,255,85},{85,255,255},{255,85,85},{255,85,255},{255,255,85},{255,255,255}};
	for (int i = 0; i < 16; i++) { pal.r[i] = ega[i][0]; pal.g[i] = ega[i][1]; pal.b[i] = ega[i][2]; }
	for (int i = 0; i < 15; i++) priBands[i] = 42 + (190 - 42) * i / 14;
}

const View *Graphics::view(int n) {
	auto it = _views.find(n);
	View *vw = nullptr;
	if (it != _views.end()) vw = it->second.get();
	else {
		const ResEntry *e = _rm.find((uint8_t)ResType::View, (uint16_t)n);
		if (!e) return nullptr;
		std::vector<uint8_t> d;
		auto v = std::make_unique<View>();
		if (!_rm.read(*e, d) || !parseView(d, *v)) return nullptr;
		vw = (_views[n] = std::move(v)).get();
	}
	// A view's own palette is merged into the system palette (entries it marks as used) the first
	// time it is drawn after each new picture palette.
	if (vw->hasPalette && _merged[n] != palGeneration) {
		dirty = true;
		_merged[n] = palGeneration;
		std::vector<uint8_t> &map = _remap[n];
		map.resize(256);
		for (int i = 0; i < 256; i++) map[i] = (uint8_t)i;
		const Palette &vp = vw->palette;
		bool pix[256] = {};                                    // indices actually on screen can't be reassigned
		for (uint8_t px : bg) pix[px] = true;
		auto sameColor = [&](int i, int j) { return pal.r[j] == vp.r[i] && pal.g[j] == vp.g[i] && pal.b[j] == vp.b[i]; };
		for (int i = 0; i < 256; i++) {
			if (!vp.used[i]) continue;
			if (!pal.used[i] || sameColor(i, i)) {            // free slot, or already the right color
				pal.r[i] = vp.r[i]; pal.g[i] = vp.g[i]; pal.b[i] = vp.b[i]; pal.used[i] = true;   // claimed until the game releases the range
				continue;
			}
			int found = -1;                                    // an identical color elsewhere?
			for (int j = 0; j < 256 && found < 0; j++) if (pal.used[j] && sameColor(i, j)) found = j;
			for (int j = 255; j >= 0 && found < 0; j--)       // otherwise any free slot
				if (!pal.used[j] && !pix[j]) { pal.r[j] = vp.r[i]; pal.g[j] = vp.g[i]; pal.b[j] = vp.b[i]; pal.used[j] = true; found = j; }
			if (found < 0) {                                   // palette full: closest color already there
				int bd = 1 << 30;
				for (int j = 0; j < 256; j++) {
					if (!pal.used[j]) continue;
					int dr = pal.r[j] - vp.r[i], dg = pal.g[j] - vp.g[i], db = pal.b[j] - vp.b[i], d = dr * dr + dg * dg + db * db;
					if (d < bd) { bd = d; found = j; }
				}
			}
			if (found >= 0) map[i] = (uint8_t)found;
		}
	}
	return vw;
}

const Font *Graphics::font(int n) {
	auto it = _fonts.find(n);
	if (it != _fonts.end()) return it->second.get();
	const ResEntry *e = _rm.find((uint8_t)ResType::Font, (uint16_t)n);
	if (!e) return nullptr;
	std::vector<uint8_t> d;
	if (!_rm.read(*e, d) || d.size() < 6) return nullptr;
	auto f = std::make_unique<Font>();
	auto rd = [&](size_t p) { return p + 1 < d.size() ? d[p] | (d[p + 1] << 8) : 0; };
	f->first = rd(0);
	int count = rd(2);
	f->height = rd(4);
	f->chars.resize(count);
	for (int i = 0; i < count; i++) {
		size_t o = rd(6 + 2 * i);
		if (o + 2 > d.size()) continue;
		FontChar &c = f->chars[i];
		c.w = d[o]; c.h = d[o + 1];
		c.stride = (c.w + 7) / 8;
		size_t n = (size_t)c.stride * c.h;
		if (o + 2 + n <= d.size()) c.rows.assign(d.begin() + o + 2, d.begin() + o + 2 + n);
		else c.h = 0;
	}
	return (_fonts[n] = std::move(f)).get();
}

std::string Graphics::text(int res, int index) {
	const ResEntry *e = _rm.find((uint8_t)ResType::Text, (uint16_t)res);
	std::vector<uint8_t> d;
	if (!e || !_rm.read(*e, d)) return "";
	size_t p = 0;
	for (int i = 0; i < index; i++) {
		while (p < d.size() && d[p]) p++;
		p++;
	}
	std::string s;
	while (p < d.size() && d[p]) s += (char)d[p++];
	return s;
}

int Graphics::textWidth(const std::string &s, int fontNo) {
	const Font *f = font(fontNo);
	int w = 0;
	if (f) for (unsigned char c : s) w += f->charWidth(c);
	return w;
}

void Graphics::drawTextInto(uint8_t *frame, const std::string &s, int x, int y, int color, int fontNo) {
	const Font *f = font(fontNo);
	if (!f) return;
	for (unsigned char c : s) {
		int idx = c - f->first;
		if (idx >= 0 && idx < (int)f->chars.size()) {
			const FontChar &ch = f->chars[idx];
			for (int j = 0; j < ch.h; j++) for (int i = 0; i < ch.w; i++)
				if (ch.rows[(size_t)j * ch.stride + i / 8] & (0x80 >> (i % 8))) {
					int sx = x + i, sy = y + j;
					if (sx >= 0 && sy >= 0 && sx < kScreenW && sy < kScreenH) frame[(size_t)sy * kScreenW + sx] = (uint8_t)color;
				}
		}
		x += f->charWidth(c);
	}
}

void Graphics::drawChar(const Font &f, int c, int x, int y, int color, bool grey) {
	dirty = true;
	int idx = c - f.first;
	if (idx < 0 || idx >= (int)f.chars.size()) return;
	const FontChar &ch = f.chars[idx];
	for (int j = 0; j < ch.h; j++)
		for (int i = 0; i < ch.w; i++) {
			int sx = x + i, sy = y + j;
			int bits = ch.rows[(size_t)j * ch.stride + i / 8];
			if (grey) bits &= (sy & 1) ? 0xaa : 0x55;   // every other pixel, offset on odd screen rows
			if (!(bits & (0x80 >> (i % 8)))) continue;
			if (sx < 0 || sy < 0 || sx >= kScreenW || sy >= kScreenH) continue;
			size_t o = (size_t)sy * kScreenW + sx;
			screen[o] = bg[o] = (uint8_t)color;
		}
}

bool Graphics::drawPic(int n) {
	framesValid = false;   // a new picture: nothing to ease from
	const ResEntry *e = _rm.find((uint8_t)ResType::Pic, (uint16_t)n);
	if (!e) return false;
	std::vector<uint8_t> d;
	if (!_rm.read(*e, d)) return false;
	Picture p;
	std::string err;
	if (!jones::drawPicture(d, p, &err)) return false;
	bg = p.visual; bgPri = p.priority; bgCtl = p.control;
	std::memcpy(priBands, p.priBands, sizeof priBands);
	if (p.hasPalette) { pal = p.palette; palGeneration++; if (getenv("JTRACE")) fprintf(stderr, "pic %d palette gen %d\n", n, palGeneration); }
	screen = bg;
	pri = bgPri;
	curPic = n;
	picNotValid = false;
	return true;
}

int Graphics::priorityForY(int y) const {
	int p = 0;
	for (int i = 0; i < 14; i++) if (y >= priBands[i]) p = i + 1;
	return p;
}

void Graphics::blitCel(const Cel &c, int x, int y, int priority, bool mirror, bool toBg, int viewNo) {
	const uint8_t *remap = nullptr;
	if (viewNo >= 0) { auto it = _remap.find(viewNo); if (it != _remap.end() && _merged[viewNo] == palGeneration) remap = it->second.data(); }
	dirty = true;
	for (int j = 0; j < c.h; j++) {
		int sy = y + j;
		if (sy < 0 || sy >= kScreenH) continue;
		for (int i = 0; i < c.w; i++) {
			int sx = x + i;
			if (sx < 0 || sx >= kScreenW) continue;
			uint8_t v = c.px[(size_t)j * c.w + (mirror ? c.w - 1 - i : i)];
			if (v == c.clear) continue;
			size_t o = (size_t)sy * kScreenW + sx;
			if (!toBg && priority < pri[o]) continue;   // hidden behind something of higher priority
			if (toBg && priority >= 0 && priority < bgPri[o]) continue;   // drawn into the picture: stays behind its higher-priority parts
			if (remap) v = remap[v];
			screen[o] = v;
			if (priority >= 0) pri[o] = (uint8_t)priority;
			if (toBg) { bg[o] = v; if (priority >= 0) bgPri[o] = (uint8_t)priority; }
		}
	}
}

void Graphics::setCursor(int resNum) {
	if (resNum == cursorNum) return;
	cursorNum = resNum;
	_cursor.clear();
	const ResEntry *e = _rm.find((uint8_t)ResType::Cursor, (uint16_t)resNum);
	std::vector<uint8_t> d;
	if (!e || !_rm.read(*e, d) || d.size() < 68) return;
	cursorHotX = d[0] | (d[1] << 8);
	cursorHotY = d[2] | (d[3] << 8);
	_cursor.assign(16 * 16, 255);   // 255 = transparent here; 0 black, 1 white
	for (int y = 0; y < 16; y++) {
		int mask = d[4 + 2 * y] | (d[5 + 2 * y] << 8);   // little-endian rows; a set bit means transparent
		int pix = d[36 + 2 * y] | (d[37 + 2 * y] << 8);
		for (int x = 0; x < 16; x++) {
			int bit = 0x8000 >> x;
			if (!(mask & bit)) _cursor[y * 16 + x] = (pix & bit) ? 1 : 0;   // 1 white, 0 black
		}
	}
	dirty = true;
}

void Graphics::setFrontend(Frontend *f) {
	if (_fe && _fe != f) _fe->refreshPointer = nullptr;
	_fe = f;
	if (_fe) _fe->refreshPointer = [this](float t) { refreshPointer(t); };
}

Graphics::~Graphics() { if (_fe) _fe->refreshPointer = nullptr; }

void Graphics::renderEased(float t) {
	{ int mx, my; if (_fe && _fe->mousePos(mx, my) && cursorVisible) { cursorX = mx; cursorY = my; } }
	std::vector<uint8_t> keepScreen = screen, keepPri = pri;
	screen = bg;
	pri = bgPri;
	for (const DrawnCel &d : framePrev) {
		int left = d.left, top = d.top;
		for (const DrawnCel &c : frameCur)
			if (c.key == d.key) {
				int dx = c.left - d.left, dy = c.top - d.top;
				if (std::abs(dx) <= 48 && std::abs(dy) <= 48) { left = d.left + (int)(dx * t + (dx < 0 ? -0.5f : 0.5f)); top = d.top + (int)(dy * t + (dy < 0 ? -0.5f : 0.5f)); }
				break;
			}
		const View *vw = view(d.view);
		if (!vw || d.loop < 0 || d.loop >= (int)vw->loops.size()) continue;
		const Loop &L = vw->loops[d.loop];
		if (d.cel < 0 || d.cel >= (int)L.cels.size()) continue;
		blitCel(L.cels[d.cel], left, top, d.pri, d.mirror, false, d.view);
	}
	for (const auto &tp : textOverlay) if (tp.first < screen.size()) screen[tp.first] = tp.second;   // Displayed text over the objects
	keepFrames = true;
	present();
	keepFrames = false;
	screen.swap(keepScreen);
	pri.swap(keepPri);
	dirty = false;
}

void Graphics::refreshPointer(float t) {
	if (!_fe || dirty) return;   // the game is about to present itself
	if (smooth && framesValid && !framePrev.empty() && t > 0.0f && t < 1.0f) { renderEased(t); return; }
	if (!cursorVisible || _cursor.empty()) return;
	int mx, my;
	if (_fe->mousePos(mx, my) && (mx != cursorX || my != cursorY)) { cursorX = mx; cursorY = my; keepFrames = true; present(); keepFrames = false; }
}

// Captions: the line wrapped to the picture's width, white on a black band along the bottom (up to three lines;
// a longer one keeps its last three, the end of what is being said).
void Graphics::drawCaption(uint8_t *frame, const std::string &text) {
	const int fontNo = 0, maxW = kScreenW - 12;
	const Font *f = font(fontNo);
	if (!f) return;
	std::vector<std::string> lines;
	std::string cur, word;
	auto flushWord = [&]() {
		if (word.empty()) return;
		std::string t = cur.empty() ? word : cur + " " + word;
		if (!cur.empty() && textWidth(t, fontNo) > maxW) { lines.push_back(cur); cur = word; }
		else cur = t;
		word.clear();
	};
	for (char c : text) { if (c == ' ' || c == '\n') flushWord(); else word += c; }
	flushWord();
	if (!cur.empty()) lines.push_back(cur);
	if (lines.size() > 3) lines.erase(lines.begin(), lines.end() - 3);
	const int lh = f->height + 1, top = kScreenH - 3 - lh * (int)lines.size();
	for (int y = std::max(0, top - 2); y < kScreenH; y++) for (int x = 0; x < kScreenW; x++) frame[(size_t)y * kScreenW + x] = 0;
	for (size_t i = 0; i < lines.size(); i++)
		drawTextInto(frame, lines[i], (kScreenW - textWidth(lines[i], fontNo)) / 2, top + (int)i * lh, 255, fontNo);
}

// Captions as the floppy printed the same lines (Print in Interface.sc with gBubbleWindow, BubbleWindow in script
// 113): the text in gUserFont, wrapped to 100 pixels and centred, at (5, 5) in a window 10 pixels larger than the
// text. A clerk's line puts the window against the tail (cel tNum - 1 of view 0, loop = colour scheme) whose tip is
// at (tailX, tailY); other lines are centred in the 320x190 window area. The window: back colour fill except the
// corners, corner cels 12-15, a black edge line, then the tail. View 0's colours are matched to the nearest entries
// of the current palette instead of being merged into it, so the game's palette is never touched.
void Graphics::drawBubble(uint8_t *frame, const CaptionInfo &c) {
	auto it = _views.find(0);
	const View *vw = nullptr;
	if (it != _views.end()) vw = it->second.get();
	else {
		const ResEntry *e = _rm.find((uint8_t)ResType::View, 0);
		std::vector<uint8_t> d;
		auto v = std::make_unique<View>();
		if (e && _rm.read(*e, d) && parseView(d, *v)) vw = (_views[0] = std::move(v)).get();
	}
	const Font *f = font(c.font);
	int fontNo = c.font;
	if (!f) { f = font(0); fontNo = 0; }
	if (!vw || c.loop < 0 || c.loop >= (int)vw->loops.size() || vw->loops[c.loop].cels.size() < 16 || !f) {
		drawCaption(frame, c.text);
		return;
	}
	const Loop &lp = vw->loops[c.loop];
	// Nearest palette entry for an RGB colour (the script's palFIND_COLOR) and for each of view 0's own colours.
	auto nearest = [&](int r, int g, int b) {
		int best = 0; long bd = -1;
		for (int i = 0; i < 256; i++) {
			long dr = pal.r[i] - r, dg = pal.g[i] - g, db = pal.b[i] - b, dd = dr * dr + dg * dg + db * db;
			if (bd < 0 || dd < bd) { bd = dd; best = i; }
		}
		return best;
	};
	uint8_t remap[256];
	for (int i = 0; i < 256; i++) remap[i] = (uint8_t)i;
	if (vw->hasPalette) for (int i = 0; i < 256; i++) if (vw->palette.used[i]) remap[i] = (uint8_t)nearest(vw->palette.r[i], vw->palette.g[i], vw->palette.b[i]);
	const int fore = c.color >= 0 ? c.color : nearest(164, 59, 59);
	const int back = c.back >= 0 ? c.back : nearest(248, 236, 156);
	const int black = nearest(0, 0, 0);   // vColor 0

	// Text size as TextSize gives it for Print's DText (width 100: the box keeps that width however short the text),
	// then the dialog (+5 on each side, text at 5,5).
	const std::vector<std::string> lines = wrapText(c.text, 100, fontNo);
	const int tw = 100;
	const int th = (int)lines.size() * f->height;
	const int w = tw + 10, h = th + 10;
	int left = (320 - w) / 2, top = (190 - h) / 2, right = left + w, bottom = top + h;

	auto celW = [&](int n) { return n >= 0 && n < (int)lp.cels.size() ? lp.cels[n].w : 0; };
	auto celH = [&](int n) { return n >= 0 && n < (int)lp.cels.size() ? lp.cels[n].h : 0; };
	int tailLeft = 0, tailTop = 0, tailRight = 0, tailBottom = 0;
	const int tNum = c.tail ? c.tNum : 0;
	if (tNum >= 1 && tNum <= 12) {
		const int tc = tNum - 1, temp0 = w, temp1 = h, p3 = c.tailX, p4 = c.tailY;
		if (tNum == 1 || tNum >= 9) tailTop = p4 - celH(tc);
		else if (tNum >= 3 && tNum <= 7) tailTop = p4;
		else tailTop = p4 - celH(tc) / 2;
		if (tNum <= 4 || tNum == 12) tailLeft = p3 - celW(tc);
		else if (tNum >= 5 && tNum <= 10) tailLeft = p3;
		else tailLeft = p3 - celW(tc) / 2;
		tailBottom = tailTop + celH(tc);
		tailRight = tailLeft + celW(tc);
		if (tNum <= 3) { right = tailLeft + 1; left = right - temp0; }
		else if (tNum <= 6) { top = tailBottom - 1; bottom = top + temp1; }
		else if (tNum <= 9) { left = tailRight - 1; right = left + temp0; }
		else { bottom = tailTop + 1; top = bottom - temp1; }
		switch (tNum) {
		case 1: case 9: bottom = tailBottom + 12; top = bottom - temp1; break;
		case 2: case 8: bottom = (tailBottom + tailTop) / 2 + temp1 / 2; top = bottom - temp1; break;
		case 3: case 7: top = tailTop - 12; bottom = top + temp1; break;
		case 4: case 12: right = tailRight + 12; left = right - temp0; break;
		case 5: case 11: right = (tailRight + tailLeft) / 2 + temp0 / 2; left = right - temp0; break;
		case 6: case 10: left = tailLeft - 12; right = left + temp0; break;
		}
		if (temp1 <= 24 && (tNum <= 3 || (tNum >= 7 && tNum <= 9))) { top = tailTop - 6; bottom = top + temp1; }
	}

	auto put = [&](int x, int y, int col) { if (x >= 0 && y >= 0 && x < kScreenW && y < kScreenH) frame[(size_t)y * kScreenW + x] = (uint8_t)col; };
	auto fill = [&](int t, int l, int b, int r) { for (int y = t; y < b; y++) for (int x = l; x < r; x++) put(x, y, back); };
	auto cel = [&](int n, int x, int y) {
		if (n < 0 || n >= (int)lp.cels.size()) return;
		const Cel &cl = lp.cels[n];
		for (int j = 0; j < cl.h; j++) for (int i = 0; i < cl.w; i++) {
			uint8_t v = cl.px[(size_t)j * cl.w + i];
			if (v != cl.clear) put(x + i, y + j, remap[v]);
		}
	};
	fill(top + 12, left + 12, bottom - 12, right - 12);
	fill(top, left + 12, top + 12, right - 12);
	fill(top + 12, left, bottom - 12, left + 12);
	fill(bottom - 12, left + 12, bottom, right - 12);
	fill(top + 12, right - 12, bottom - 12, right);
	cel(12, left, top);
	cel(13, right - celW(13), top);
	cel(14, left, bottom - celH(14));
	cel(15, right - celW(15), bottom - celH(15));
	for (int x = left + 12; x <= right - 12; x++) { put(x, top, black); put(x, bottom - 1, black); }
	for (int y = top + 12; y <= bottom - 12; y++) { put(left, y, black); put(right - 1, y, black); }
	if (tNum >= 1 && tNum <= 12 && c.drawTail) cel(tNum - 1, tailLeft, tailTop);
	// DText mode 1: each line centred in the text's width, from (5, 5) inside the window.
	int ly = top + 5;
	for (const std::string &ln : lines) {
		int lx = left + 5 + (tw - textWidth(ln, fontNo)) / 2;
		for (unsigned char ch : ln) {
			const int ci = ch - f->first;
			if (ci >= 0 && ci < (int)f->chars.size()) {
				const FontChar &fc = f->chars[ci];
				for (int y = 0; y < fc.h; y++) for (int x = 0; x < fc.w; x++)
					if (fc.rows[(size_t)y * fc.stride + x / 8] & (0x80 >> (x % 8))) put(lx + x, ly + y, fore);
			}
			lx += f->charWidth(ch);
		}
		ly += f->height;
	}
}

// Line breaking as the interpreters do it (scidhv 1a79:0129, SCIV256 19a8:00fb): a line ends at a newline (CR, LF,
// CR LF or LF CR), or at the last space whose text before it fits; a line with no space breaks inside the word. The
// space a line breaks at is dropped, one only. A newline at the very end adds no empty line; empty text has no lines.
std::vector<std::string> Graphics::wrapText(const std::string &s, int maxw, int fontNo) {
	std::vector<std::string> lines;
	auto width = [&](size_t from, size_t n) { return textWidth(s.substr(from, n), fontNo); };
	size_t p = 0;
	while (p < s.size()) {
		const size_t start = p;
		size_t n = 0, brk = 0, resume = start;   // brk: length of the line up to the last space that fit (0 = none yet)
		for (;;) {
			const char c = p < s.size() ? s[p] : '\0';
			if (c == '\r' || c == '\n') {
				if (c == '\r' && p + 1 < s.size() && s[p + 1] == '\n') p++;
				else if (c == '\n' && p + 1 < s.size() && s[p + 1] == '\r' && !(p + 2 < s.size() && s[p + 2] == '\n')) p++;
				if (brk && width(start, n) > maxw) { p = resume; n = brk; }
				else p++;
				break;
			}
			if (c == '\0') {
				if (brk && width(start, n) > maxw) { p = resume; n = brk; }
				break;
			}
			if (c == ' ') {
				if (width(start, n) > maxw) { p = resume; n = brk; break; }
				resume = p + 1; brk = n;
			}
			n++; p++;
			if (!brk && width(start, n) > maxw) {
				if (n > 1) n--;   // the interpreter would loop forever on one character wider than the line
				p = resume + n;
				break;
			}
		}
		lines.push_back(s.substr(start, n));
	}
	return lines;
}

const uint8_t *Graphics::composeFrame() {
	bool showCursor = cursorVisible && !_cursor.empty();
	const CaptionInfo cap = caption ? caption() : CaptionInfo();
	captionShown = cap.key();
	if (!showCursor && !overlay && !toast && !hostButtons && captionShown.empty()) return screen.data();
	_withCursor = screen;
	if (overlay) overlay(_withCursor.data());
	if (hostButtons) hostButtons(_withCursor.data());
	if (!cap.text.empty()) drawBubble(_withCursor.data(), cap);
	if (toast) toast(_withCursor.data());
	if (showCursor) for (int y = 0; y < 16; y++)
		for (int x = 0; x < 16; x++) {
			uint8_t c = _cursor[y * 16 + x];
			int sx = cursorX - cursorHotX + x, sy = cursorY - cursorHotY + y;
			if (c == 255 || sx < 0 || sy < 0 || sx >= kScreenW || sy >= kScreenH) continue;
			_withCursor[(size_t)sy * kScreenW + sx] = c ? 255 : 0;   // palette entries 0 (black) and 255 (white)
		}
	return _withCursor.data();
}

void Graphics::present() {
	dirty = false;
	if (!keepFrames) framesValid = false;   // anything presented besides Animate and our eased frames (sub-screens, dialogs) ends the easing
	if (!_fe) return;
	// A new picture waiting for its transition: the display keeps what it shows until the transition runs.
	if (transitionPending && !_shown.empty()) { _fe->present(_shown.data(), _shownPal); return; }
	const uint8_t *f = composeFrame();
	_fe->present(f, pal);
	_shown.assign(f, f + (size_t)kScreenW * kScreenH);
	_shownPal = pal;
}

// The interpreter's transitions (seg 19DB, function 001E, a jump table on the style's low byte). Rectangles are in
// picture-port coordinates, which are screen coordinates here. With bit 15 of the style the screen is first wiped to
// black the same way (the mirror-image movement), then the new picture is revealed. Only the sideways wipe waits for
// the timer in the original (one strip per tick); the others ran as fast as the machine could copy, so here they get a
// tick per step (or per few steps) to be seen at all.
void Graphics::runTransition() {
	transitionPending = false;
	pendingPolls = 0;
	// The clock advances by the same number of ticks with or without a display (headless replays must match).
	const bool visible = _fe && !_shown.empty();
	const int style = showStyle & 0xff;
	const bool blackFirst = (showStyle & 0x8000) != 0;
	const uint8_t *target = composeFrame();
	std::vector<uint8_t> next(target, target + (size_t)kScreenW * kScreenH);
	std::vector<uint8_t> cur = visible ? _shown : next;
	_inTransition = true;
	auto put = [&](int l, int t, int r, int b, bool black) {
		l = std::max(0, l); t = std::max(0, t); r = std::min(kScreenW, r); b = std::min(kScreenH, b);
		for (int y = t; y < b; y++)
			for (int x = l; x < r; x++) {
				size_t o = (size_t)y * kScreenW + x;
				cur[o] = black ? 0 : next[o];
			}
	};
	auto show = [&](const Palette &p) {
		if (visible) _fe->present(cur.data(), p);
		if (transitionTick) transitionTick();
	};
	auto run = [&](bool black) {
		switch (style) {
		case 0: case 1: {   // two strips from the centre outwards (+) or from the edges inwards (-), function 0846
			bool vert = style == 0;   // style 0: 8-pixel columns; style 1: 5-pixel rows
			int d = vert ? (black ? -8 : 8) : (black ? -5 : 5);
			int a = vert ? (d > 0 ? 152 : 0) : (d > 0 ? 90 : 0), b2 = vert ? (d > 0 ? 160 : kScreenW - 8) : (d > 0 ? 95 : kScreenH - 5);
			for (int i = 0; i < 20; i++) {
				if (vert) { put(a, 0, a + 8, kScreenH, black); put(b2, 0, b2 + 8, kScreenH, black); }
				else { put(0, a, kScreenW, a + 5, black); put(0, b2, kScreenW, b2 + 5, black); }
				a -= d; b2 += d;
				show(pal);
			}
			break;
		}
		case 2: case 3: {   // an 8-pixel column across the screen, one per tick: from the right (2) or the left (3), function 04BD
			int d = (style == 2) != black ? -8 : 8;
			int x = d < 0 ? kScreenW - 8 : 0;
			for (int i = 0; i < 40; i++, x += d) { put(x, 0, x + 8, kScreenH, black); show(pal); }
			break;
		}
		case 4: case 5: {   // a 5-pixel row down the screen: from the bottom (4) or the top (5), function 0566
			int d = (style == 4) != black ? -5 : 5;
			int y = d < 0 ? kScreenH - 5 : 0;
			for (int i = 0; i < 40; i++, y += d) { put(0, y, kScreenW, y + 5, black); if (i % 2) show(pal); }
			break;
		}
		case 6: case 7: {   // a box growing from the centre (7) or closing in from the edges (6), function 05EE
			int dir = (style == 7) != black ? 1 : -1;
			int c = dir > 0 ? 1 : 20;
			for (int i = 0; i < 20; i++, c += dir) {
				put(160 - 8 * c, 95 - 5 * c, 160 + 8 * c, 100 - 5 * c, black);                // top
				put(160 - 8 * c, 100 - 5 * c, 168 - 8 * c, 90 + 5 * c, black);               // left
				put(160 - 8 * c, 90 + 5 * c, 160 + 8 * c, 95 + 5 * c, black);                // bottom
				put(152 + 8 * c, 100 - 5 * c, 160 + 8 * c, 90 + 5 * c, black);               // right
				show(pal);
			}
			break;
		}
		case 8: {   // 8x8 blocks in a pseudo-random order (a 10-bit shift register, taps 0x240), function 0745
			int v = 0x4d2 & 0x240;
			for (int i = 0; i < 1024; i++) {
				v = (v & 1) ? (v / 2) ^ 0x240 : v / 2;
				int x = (v % 40) * 8, y = (v / 40) * 8;
				put(x, y, x + 8, y + 8, black);
				if (i % 64 == 63) show(pal);
			}
			put(0, 0, 8, 8, black);
			break;
		}
		case 10: {   // fade the palette out, show the new picture black, fade in (function 001E, style 10)
			if (black) break;
			auto scaled = [](const Palette &p, int pct) {
				Palette q = p;
				for (int i = 0; i < 256; i++) { q.r[i] = (uint8_t)(p.r[i] * pct / 100); q.g[i] = (uint8_t)(p.g[i] * pct / 100); q.b[i] = (uint8_t)(p.b[i] * pct / 100); }
				return q;
			};
			for (int pct = 100; pct >= 0; pct -= 10) show(scaled(_shownPal, pct));
			put(0, 0, kScreenW, kScreenH, false);
			for (int pct = 10; pct <= 100; pct += 10) show(scaled(pal, pct));
			break;
		}
		default: break;   // 9 and 11 and up: shown at once here (9 shows the whole port at once in the original too)
		}
	};
	if (blackFirst) run(true);
	run(false);
	_inTransition = false;
	present();
}

} // namespace jones

namespace jones {
namespace {
void put32(std::vector<uint8_t> &o, uint32_t v) { for (int i = 0; i < 4; i++) o.push_back((v >> (8 * i)) & 255); }
bool get32(const uint8_t *&p, const uint8_t *end, uint32_t &v) {
	if (end - p < 4) return false;
	v = p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
	p += 4;
	return true;
}
} // namespace

void Graphics::saveState(std::vector<uint8_t> &out) const {
	for (int i = 0; i < 256; i++) { out.push_back(pal.r[i]); out.push_back(pal.g[i]); out.push_back(pal.b[i]); out.push_back(pal.used[i] ? 1 : 0); }
	put32(out, (uint32_t)curPic);
	put32(out, picNotValid ? 1 : 0);
	put32(out, (uint32_t)ports.size());
	put32(out, (uint32_t)curPort);
	for (const Port &pt : ports) for (int v : {pt.frame.l, pt.frame.t, pt.frame.r, pt.frame.b, pt.ox, pt.oy, pt.fore, pt.back, pt.penX, pt.penY, pt.font}) put32(out, (uint32_t)v);
	for (int i = 0; i < 15; i++) put32(out, (uint32_t)priBands[i]);
	put32(out, (uint32_t)_merged.size());
	for (auto &kv : _merged) { put32(out, (uint32_t)kv.first); put32(out, (uint32_t)kv.second); }
	put32(out, (uint32_t)_remap.size());
	for (auto &kv : _remap) {
		put32(out, (uint32_t)kv.first);
		put32(out, (uint32_t)kv.second.size());
		out.insert(out.end(), kv.second.begin(), kv.second.end());
	}
}

void Graphics::loadState(const uint8_t *&p, const uint8_t *end) {
	uint32_t v, n;
	if (end - p < 1024) return;
	for (int i = 0; i < 256; i++, p += 4) { pal.r[i] = p[0]; pal.g[i] = p[1]; pal.b[i] = p[2]; pal.used[i] = p[3] != 0; }
	if (!get32(p, end, v)) return;
	curPic = (int)v;
	if (!get32(p, end, v)) return;
	picNotValid = v != 0;
	uint32_t np, cp;
	if (!get32(p, end, np) || !get32(p, end, cp) || np == 0 || np > 64) return;
	ports.assign(np, Port());
	for (Port &pt : ports) {
		int *f[] = {&pt.frame.l, &pt.frame.t, &pt.frame.r, &pt.frame.b, &pt.ox, &pt.oy, &pt.fore, &pt.back, &pt.penX, &pt.penY, &pt.font};
		for (int *dst : f) { if (!get32(p, end, v)) return; *dst = (int)v; }
	}
	curPort = cp < np ? (int)cp : 0;
	for (int i = 0; i < 15; i++) { if (!get32(p, end, v)) return; priBands[i] = (int)v; }
	_merged.clear(); _remap.clear();
	if (!get32(p, end, n)) return;
	for (uint32_t i = 0; i < n; i++) { uint32_t a, b; if (!get32(p, end, a) || !get32(p, end, b)) return; _merged[(int)a] = (int)b; }
	if (!get32(p, end, n)) return;
	for (uint32_t i = 0; i < n; i++) {
		uint32_t a, len;
		if (!get32(p, end, a) || !get32(p, end, len) || (uint32_t)(end - p) < len) return;
		_remap[(int)a].assign(p, p + len);
		p += len;
	}
}

Graphics::Snap Graphics::snap() const {
	Snap s;
	s.screen = screen; s.bg = bg; s.bgPri = bgPri; s.bgCtl = bgCtl; s.pri = pri; s.cursor = _cursor; s.shown = _shown;
	s.pal = pal; s.shownPal = _shownPal;
	s.picNotValid = picNotValid; s.transitionPending = transitionPending; s.cursorVisible = cursorVisible; s.hasPending = hasPending; s.framesValid = framesValid;
	s.curPic = curPic; s.curPort = curPort; s.nextSaved = nextSaved; s.showStyle = showStyle; s.pendingPolls = pendingPolls; s.palGeneration = palGeneration;
	s.cursorX = cursorX; s.cursorY = cursorY; s.cursorNum = cursorNum; s.cursorHotX = cursorHotX; s.cursorHotY = cursorHotY;
	s.ticks = ticks; s.lastWait = lastWait; s.zeroWaits = zeroWaits; s.timeBase = timeBase;
	for (int i = 0; i < 15; i++) s.priBands[i] = priBands[i];
	s.ports = ports; s.saved = saved; s.pending = pending;
	s.frameCur = frameCur; s.framePrev = framePrev; s.textOverlay = textOverlay;
	s.merged = _merged; s.remap = _remap; s.captionShown = captionShown;
	return s;
}

void Graphics::restore(const Snap &s) {
	screen = s.screen; bg = s.bg; bgPri = s.bgPri; bgCtl = s.bgCtl; pri = s.pri; _cursor = s.cursor; _shown = s.shown;
	pal = s.pal; _shownPal = s.shownPal;
	picNotValid = s.picNotValid; transitionPending = s.transitionPending; cursorVisible = s.cursorVisible; hasPending = s.hasPending; framesValid = s.framesValid;
	curPic = s.curPic; curPort = s.curPort; nextSaved = s.nextSaved; showStyle = s.showStyle; pendingPolls = s.pendingPolls; palGeneration = s.palGeneration;
	cursorX = s.cursorX; cursorY = s.cursorY; cursorNum = s.cursorNum; cursorHotX = s.cursorHotX; cursorHotY = s.cursorHotY;
	ticks = s.ticks; lastWait = s.lastWait; zeroWaits = s.zeroWaits; timeBase = s.timeBase;
	for (int i = 0; i < 15; i++) priBands[i] = s.priBands[i];
	ports = s.ports; saved = s.saved; pending = s.pending;
	frameCur = s.frameCur; framePrev = s.framePrev; textOverlay = s.textOverlay;
	_merged = s.merged; _remap = s.remap; captionShown = s.captionShown;
	dirty = true;
}

bool Graphics::celPixels(int viewNo, int loop, int celNo, std::vector<int> &px, int &w, int &h) {
	const View *vw = view(viewNo);
	if (!vw || loop < 0 || loop >= (int)vw->loops.size() || celNo < 0 || celNo >= (int)vw->loops[loop].cels.size()) return false;
	const Cel &c = vw->loops[loop].cels[celNo];
	auto rm = _remap.find(viewNo);
	w = c.w; h = c.h;
	px.assign((size_t)w * h, -1);
	for (size_t i = 0; i < px.size() && i < c.px.size(); i++) {
		uint8_t v = c.px[i];
		if (v == c.clear) continue;
		px[i] = rm != _remap.end() && v < rm->second.size() ? rm->second[v] : v;
	}
	return true;
}

} // namespace jones
