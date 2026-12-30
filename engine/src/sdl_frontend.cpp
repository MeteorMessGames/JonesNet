#include "sdl_frontend.h"
#include "log.h"
#include <SDL.h>
extern "C" {
#include "crt/crt_filter.h"
#include "crt/crt_gpu.h"
}
#include <cstdio>
#include <cmath>
#include <cstdlib>

namespace jones {

SdlFrontend::SdlFrontend() : _rgb((size_t)kScreenW * kScreenH) {}

SdlFrontend::~SdlFrontend() {
	if (_pad) SDL_GameControllerClose(_pad);
	if (_board) SDL_DestroyTexture(_board);
	for (auto &a : _av) if (a) SDL_DestroyTexture(a);
	if (_crtTex) SDL_DestroyTexture(_crtTex);
	if (_tex) SDL_DestroyTexture(_tex);
	if (_ren) SDL_DestroyRenderer(_ren);
	if (_win) SDL_DestroyWindow(_win);
	SDL_Quit();
}

bool SdlFrontend::init(int scale) {
	if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) != 0) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return false; }
	if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) != 0) LOGW("no gamepad support: %s", SDL_GetError());   // the game runs without one
	_win = SDL_CreateWindow("Jones in the Fast Lane", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
	                        kScreenW * scale, kScreenH * scale * 6 / 5, SDL_WINDOW_RESIZABLE);
	if (!_win) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return false; }
	_ren = SDL_CreateRenderer(_win, -1, SDL_RENDERER_PRESENTVSYNC);
	if (!_ren) _ren = SDL_CreateRenderer(_win, -1, 0);
	if (!_ren) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return false; }
	// The original VGA mode is 320x200 shown on a 4:3 monitor, so pixels are 1:1.2 tall.
	SDL_RenderSetLogicalSize(_ren, kScreenW, kScreenH * 6 / 5);
	SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
	_tex = SDL_CreateTexture(_ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, kScreenW, kScreenH);
	SDL_ShowCursor(SDL_DISABLE);   // the game draws its own pointer
	_start = SDL_GetTicks64();
	return _tex != nullptr;
}


#include "font5x7.h"

static void drawText(SDL_Renderer *r, int x, int y, const std::string &t, int scale, SDL_Color c) {
	SDL_SetRenderDrawColor(r, c.r, c.g, c.b, 255);
	for (char ch : t) {
		int u = (unsigned char)ch;
		if (u >= 'a' && u <= 'z') u -= 32;
		if (u < 32 || u > 95) u = '?';
		const uint8_t *g = kFont5x7[u - 32];
		for (int col = 0; col < 5; col++)
			for (int row = 0; row < 7; row++)
				if (g[col] & (1 << row)) { SDL_Rect px{x + col * scale, y + row * scale, scale, scale}; SDL_RenderFillRect(r, &px); }
		x += 6 * scale;
	}
}

// ---- game style (online screens) ----
// Colours of the update-screen mockup: cream panel with a thick brown border and a hard shadow, teal title bar
// (red-brown for problems), teal buttons with cream lettering.
static const SDL_Color kCream{248, 248, 240, 255}, kInk{58, 42, 26, 255}, kTeal{42, 140, 140, 255}, kRed{140, 58, 42, 255};
static const SDL_Color kGrey{107, 90, 68, 255}, kGreen{20, 110, 40, 255}, kCard{238, 232, 214, 255}, kTealDark{19, 74, 74, 255};

static void fill(SDL_Renderer *r, SDL_Rect rc, SDL_Color c) { SDL_SetRenderDrawColor(r, c.r, c.g, c.b, 255); SDL_RenderFillRect(r, &rc); }
static void frame(SDL_Renderer *r, SDL_Rect rc, SDL_Color c, int t) {
	for (int i = 0; i < t; i++) { SDL_Rect q{rc.x + i, rc.y + i, rc.w - 2 * i, rc.h - 2 * i}; SDL_SetRenderDrawColor(r, c.r, c.g, c.b, 255); SDL_RenderDrawRect(r, &q); }
}
static int textW(const std::string &t, int scale) { return (int)t.size() * 6 * scale; }
// Dark, slightly bold lettering like the game's own dialogs.
static void boldText(SDL_Renderer *r, int x, int y, const std::string &t, int scale, SDL_Color c) {
	drawText(r, x, y, t, scale, c);
	drawText(r, x + 1, y, t, scale, c);
}
static void centerText(SDL_Renderer *r, int cx, int y, const std::string &t, int scale, SDL_Color c) { boldText(r, cx - textW(t, scale) / 2, y, t, scale, c); }
static void panelBox(SDL_Renderer *r, SDL_Rect rc) {
	SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
	SDL_SetRenderDrawColor(r, 0, 0, 0, 115);
	SDL_Rect sh{rc.x + 9, rc.y + 9, rc.w, rc.h};
	SDL_RenderFillRect(r, &sh);
	fill(r, rc, kCream);
	frame(r, rc, kInk, 6);
}
// Problems ("could not ...", "failed", "out of date") get a red-brown title bar, everything else teal.
static bool alarmTitle(const std::string &t) {
	for (const char *w : {"COULD NOT", "FAILED", "ERROR", "OUT OF DATE", "CANNOT", "LOST"}) if (t.find(w) != std::string::npos) return true;
	return false;
}
static const int kTitleH = 50;   // title bar height including the border line under it
// The coloured bar across the top of a panel with the title in cream; returns the y just below it.
static int titleBar(SDL_Renderer *r, SDL_Rect panel, const std::string &title) {
	SDL_Rect bar{panel.x + 6, panel.y + 6, panel.w - 12, kTitleH - 10};
	fill(r, bar, alarmTitle(title) ? kRed : kTeal);
	fill(r, SDL_Rect{panel.x + 6, bar.y + bar.h, panel.w - 12, 4}, kInk);
	int sc = textW(title, 3) <= bar.w - 16 ? 3 : 2;
	centerText(r, bar.x + bar.w / 2, bar.y + (bar.h - 7 * sc) / 2, title, sc, kCream);
	return panel.y + kTitleH;
}
// Selected (or main) buttons are teal with cream lettering, the rest cream with a teal border. Returns the text colour.
static SDL_Color tealButton(SDL_Renderer *r, SDL_Rect rc, bool sel) {
	fill(r, rc, sel ? kTeal : kCream);
	frame(r, rc, sel ? kTealDark : kTeal, 3);
	return sel ? kCream : kTealDark;
}

SDL_Texture *SdlFrontend::makeTexture(const SkinImage &im) {
	if (im.w <= 0 || im.h <= 0 || (int)im.argb.size() < im.w * im.h) return nullptr;
	SDL_Texture *t = SDL_CreateTexture(_ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, im.w, im.h);
	if (!t) return nullptr;
	SDL_UpdateTexture(t, nullptr, im.argb.data(), im.w * 4);
	SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
	return t;
}

void SdlFrontend::setSkin(const SkinImage &board, const SkinImage avatars[4]) {
	if (_board) { SDL_DestroyTexture(_board); _board = nullptr; }
	for (auto &a : _av) if (a) { SDL_DestroyTexture(a); a = nullptr; }
	_board = makeTexture(board);
	for (int i = 0; i < 4; i++) _av[i] = makeTexture(avatars[i]);
}

void SdlFrontend::setGameOverArt(const SkinImage &logo, const SkinImage &jones, const SkinImage stars[5]) {
	auto make = [&](SDL_Texture *&t, const SkinImage &im) { if (t) SDL_DestroyTexture(t); t = makeTexture(im); if (t) SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND); };
	make(_goLogo, logo); _goLogoW = logo.w; _goLogoH = logo.h;
	make(_goJones, jones); _goJonesW = jones.w; _goJonesH = jones.h;
	for (int i = 0; i < 5; i++) make(_goStar[i], stars[i]);
	_goStarW = stars[0].w; _goStarH = stars[0].h;
}

void SdlFrontend::gameOverScreen(const std::string &winner, int week, const std::vector<Standing> &rows, const std::string &forfeit) {
	const int W = 640, H = 480;
	int prevW = 0, prevH = 0;
	currentLogical(prevW, prevH);
	hostLogical(W, H);
	struct CursorShown { int prev = SDL_ShowCursor(SDL_QUERY); CursorShown() { SDL_ShowCursor(SDL_ENABLE); } ~CursorShown() { SDL_ShowCursor(prev); } } cursorShown;
	struct CtlMenuGone { std::string &m; std::string before; ~CtlMenuGone() { m = before; } } ctlMenuGone{_ctlMenu, _ctlMenu};
	const SDL_Rect P{14, 10, 612, 460}, ok{240, P.y + P.h - 52, 160, 36};
	// Game pixels are 1:1.2: every picture is drawn 1.2 times as tall as wide.
	const int logoW = _goLogoW * 3 / 2, logoH = _goLogoH * 9 / 5, jW = _goJonesW * 2, jH = _goJonesH * 12 / 5, sW = _goStarW * 3, sH = _goStarH * 18 / 5;
	const int logoX = 320 - logoW / 2, logoY = P.y + 62;
	const int jlX = logoX - jW - 14, jrX = logoX + logoW + 14, jY = logoY + 14;
	const SDL_Point stars[8] = {{36, logoY + 10}, {50, logoY + 120}, {30, logoY + 190}, {jlX + 20, logoY - 2}, {jrX + 70, logoY - 2}, {586, logoY + 30}, {570, logoY + 140}, {596, logoY + 200}};
	const uint64_t t0 = SDL_GetTicks64();
	bool done = false, down = false;
	while (!done) {
		ctlPoll();
		_ctlMenu = "menu GAME OVER\n> [0] OK\n";
		if (!_ctlPick.empty()) { _ctlPick.clear(); done = true; }
		SDL_Event ev;
		while (SDL_PollEvent(&ev)) {
			if (ev.type == SDL_QUIT) { _quit = true; applyLogicalSize(); throw QuitRequested(); }
			if (ev.type == SDL_KEYDOWN) {
				SDL_Keycode k = ev.key.keysym.sym;
				if (k == SDLK_F11) { toggleFullscreen(); hostLogical(W, H); }
				else if (k == SDLK_RETURN || k == SDLK_KP_ENTER || k == SDLK_ESCAPE || k == SDLK_SPACE) done = true;
			}
			if (ev.type == SDL_MOUSEBUTTONDOWN && ev.button.button == SDL_BUTTON_LEFT) down = true;
			if (ev.type == SDL_MOUSEBUTTONUP && ev.button.button == SDL_BUTTON_LEFT && down) done = true;   // a click anywhere: OK
		}
		const uint64_t now = SDL_GetTicks64();
		if (_board) drawBackdrop(); else { SDL_SetRenderDrawColor(_ren, 8, 10, 24, 255); SDL_RenderClear(_ren); }
		panelBox(_ren, P);
		titleBar(_ren, P, "GAME OVER");
		if (_goLogo) { SDL_Rect d{logoX, logoY, logoW, logoH}; SDL_RenderCopy(_ren, _goLogo, nullptr, &d); }
		if (_goJones) {   // Jones leaps up and down a little either side of the logo
			const int bob = (int)(6 * std::sin((now - t0) / 260.0));
			SDL_Rect l{jlX, jY - bob, jW, jH}, r{jrX, jY + bob, jW, jH};
			SDL_RenderCopyEx(_ren, _goJones, nullptr, &l, 0, nullptr, SDL_FLIP_HORIZONTAL);
			SDL_RenderCopy(_ren, _goJones, nullptr, &r);
		}
		for (int i = 0; i < 8; i++) {   // the stars change colour, each at its own pace (as in the win scene)
			SDL_Texture *t = _goStar[(i + (int)((now - t0) / (180 + 40 * (i % 3)))) % 5];
			if (t) { SDL_Rect d{stars[i].x, stars[i].y, sW, sH}; SDL_RenderCopy(_ren, t, nullptr, &d); }
		}
		int y = logoY + logoH + 26;
		const std::string head = winner + " WINS!";
		centerText(_ren, 320, y, head, textW(head, 4) <= P.w - 40 ? 4 : 3, kInk); y += 40;
		const std::string sub = forfeit.empty() ? "ALL FOUR GOALS REACHED IN WEEK " + std::to_string(week) : forfeit + " RAN OUT OF TIME IN WEEK " + std::to_string(week);
		centerText(_ren, 320, y, sub, 2, kGrey); y += 30;
		const int x0 = 52, colX = x0 + 190, colW = 96;
		fill(_ren, SDL_Rect{x0 - 10, y - 8, W - 2 * x0 + 20, 32 + 20 * (int)rows.size()}, kCard);
		boldText(_ren, x0, y, "PLAYER", 2, kInk);
		static const char *cols[4] = {"MONEY", "HAPPY", "EDUC", "CAREER"};
		for (int i = 0; i < 4; i++) boldText(_ren, colX + i * colW, y, cols[i], 2, kInk);
		for (size_t r = 0; r < rows.size(); r++) {
			const int yy = y + 24 + 20 * (int)r;
			const SDL_Color c = rows[r].winner ? kGreen : kInk;
			std::string n = rows[r].name.substr(0, 14);
			boldText(_ren, x0, yy, n, 2, c);
			if (rows[r].outOfTime) boldText(_ren, colX, yy, "OUT OF TIME", 2, kGrey);   // forfeited: no standing
			else for (int i = 0; i < 4; i++) boldText(_ren, colX + i * colW, yy, std::to_string(rows[r].pct[i]) + "%", 2, c);
		}
		SDL_Color tc = tealButton(_ren, ok, true);
		centerText(_ren, ok.x + ok.w / 2, ok.y + 11, "OK", 2, tc);
		show();
		SDL_Delay(16);
	}
	restoreLogical(prevW, prevH);
}

void SdlFrontend::setComputer(const SkinImage &im, bool smooth) {
	if (_computer) { SDL_DestroyTexture(_computer); _computer = nullptr; }
	const char *old = SDL_GetHint(SDL_HINT_RENDER_SCALE_QUALITY);
	std::string keep = old ? old : "";
	SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, smooth ? "linear" : "nearest");   // smooth: a picture made big beforehand; else the game's pixels, kept sharp
	_computer = makeTexture(im);
	SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, keep.empty() ? "nearest" : keep.c_str());
	_compW = im.w; _compH = im.h;
}

// Full-screen host screens draw at 640x480; put back whatever the caller had (the game's own mapping, or an enclosing
// menu's 640x480), or the game would read every click at the wrong place afterwards.
// Host screens (menus, lobby, reconnect, update screens, newspaper) draw at 640x480. With a CRT filter on they draw
// into a 640x480 picture instead of the window, and show() runs it through the same CRT filter as the game: every
// screen looks like it is on the same monitor. The window keeps the 640x480 logical size, so SDL maps the mouse as
// before; the filtered picture fills exactly that letterbox.
void SdlFrontend::hostLogical(int w, int h) {
	if (SDL_GetRenderTarget(_ren)) SDL_SetRenderTarget(_ren, nullptr);
	_hostOn = false;
	if (w <= 0 || h <= 0) return;
	SDL_RenderSetLogicalSize(_ren, w, h);
	if (_crtMode == 0 || w != 640 || h != 480) return;
	if (!_hostTex) {
		_hostTex = SDL_CreateTexture(_ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, 640, 480);
		if (!_hostTex) return;
	}
	if (SDL_SetRenderTarget(_ren, _hostTex) == 0) _hostOn = true;
}

// The logical size a host screen puts back when it closes (SDL reports the picture's own size while drawing into it).
void SdlFrontend::currentLogical(int &w, int &h) {
	if (_hostOn) { w = 640; h = 480; return; }
	SDL_RenderGetLogicalSize(_ren, &w, &h);
}

// show() for a host frame drawn into _hostTex: the CRT filter over it, into the window's 640x480 letterbox.
void SdlFrontend::presentHost() {
	const int SW = 640, SH = 480;
	_hostPx.resize((size_t)SW * SH);
	bool got = SDL_RenderReadPixels(_ren, nullptr, SDL_PIXELFORMAT_ARGB8888, _hostPx.data(), SW * 4) == 0;
	SDL_SetRenderTarget(_ren, nullptr);
	SDL_RenderSetLogicalSize(_ren, 0, 0);   // window pixels while the filtered picture is put up
	int dw = 0, dh = 0;
	SDL_GetRendererOutputSize(_ren, &dw, &dh);
	float k = std::min((float)dw / SW, (float)dh / SH);
	SDL_Rect dst{0, 0, std::max(2, (int)(SW * k)), std::max(2, (int)(SH * k))};
	dst.x = (dw - dst.w) / 2; dst.y = (dh - dst.h) / 2;
	SDL_SetRenderDrawColor(_ren, 0, 0, 0, 255);
	SDL_RenderClear(_ren);
	if (got) {
		crt_set_aspect(1.0f); crt_set_integer(false); crt_set_scale(0);   // square pixels, filling the letterbox
		SDL_Texture *t = nullptr;
		if (!crt_gpu_failed()) t = (SDL_Texture *)crt_gpu_render(_ren, _hostPx.data(), SW, SH, dst.w, dst.h, false);
		if (!t) {
			_hostOut.resize((size_t)dst.w * dst.h);
			crt_render(_hostOut.data(), dst.w, dst.h, _hostPx.data(), SW, SH, false);
			if (!_hostOutTex || _hostOutW != dst.w || _hostOutH != dst.h) {
				if (_hostOutTex) SDL_DestroyTexture(_hostOutTex);
				_hostOutTex = SDL_CreateTexture(_ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, dst.w, dst.h);
				_hostOutW = dst.w; _hostOutH = dst.h;
			}
			if (_hostOutTex) { SDL_UpdateTexture(_hostOutTex, nullptr, _hostOut.data(), dst.w * 4); t = _hostOutTex; }
		}
		crt_set_aspect(_square ? 1.0f : 1.0f / 1.2f); crt_set_integer(_crtMode == 0); crt_set_scale(_scaleSel);   // the game's settings again
		if (t) SDL_RenderCopy(_ren, t, nullptr, &dst);
	}
	presentWindow();
	SDL_RenderSetLogicalSize(_ren, SW, SH);
	if (SDL_SetRenderTarget(_ren, _hostTex) != 0) _hostOn = false;
}

void SdlFrontend::restoreLogical(int w, int h) {
	if (w > 0 && h > 0) { hostLogical(w, h); return; }
	hostLogical(0, 0);
	applyLogicalSize();
	SDL_SetRenderDrawBlendMode(_ren, SDL_BLENDMODE_NONE);
	dirtyFrame();
}

// Shows the system pointer while a host screen is open and puts back what was there before (the game draws its own).
struct SystemCursor {
	int prev;
	SystemCursor() : prev(SDL_ShowCursor(SDL_QUERY)) { SDL_ShowCursor(SDL_ENABLE); }
	~SystemCursor() { SDL_ShowCursor(prev); }
};

void SdlFrontend::sendingScreen(const std::function<bool()> &done, int minMs, int quietMs) {
	const int W = 640, H = 480;
	int prevW = 0, prevH = 0;
	currentLogical(prevW, prevH);
	hostLogical(W, H);
	SDL_ShowCursor(SDL_DISABLE);
	const uint64_t t0 = SDL_GetTicks64();
	const int kPicW = 68, kPicH = 55;   // the original picture: its monitor glass is x 29..47, y 8..22
	for (;;) {
		InputEvent drop;
		try { while (pollRaw(drop)) {} } catch (...) { throw; }
		uint64_t now = SDL_GetTicks64();
		if (now - t0 >= (uint64_t)minMs && done()) break;
		if (now - t0 < (uint64_t)quietMs) { SDL_Delay(5); continue; }   // the game picture stays: nothing drawn yet
		SDL_SetRenderDrawBlendMode(_ren, SDL_BLENDMODE_NONE);
		fill(_ren, SDL_Rect{0, 0, W, H}, SDL_Color{184, 208, 248, 255});
		frame(_ren, SDL_Rect{8, 8, W - 16, H - 16}, SDL_Color{29, 44, 82, 255}, 3);
		const int ph = H - 40, pw = ph * kPicW * 5 / (kPicH * 6);   // game pixels are 1:1.2
		const int px = (W - pw) / 2, py = 20;
		if (_computer) { SDL_Rect d{px, py, pw, ph}; SDL_RenderCopy(_ren, _computer, nullptr, &d); }
		const float sx = (float)pw / kPicW, sy = (float)ph / kPicH;
		SDL_Rect glass{px + (int)(29 * sx), py + (int)(8 * sy), (int)(19 * sx), (int)(15 * sy)};
		int dots = (int)(((now - t0) / 350) % 4);
		const int sc = 3;
		std::string l1 = "SENDING", l2 = "TURN" + std::string((size_t)dots, '.');
		int tw = textW("SENDING", sc) - sc, th = 7 * sc * 2 + 10;
		int tx = glass.x + (glass.w - tw) / 2, ty = glass.y + (glass.h - th) / 2;
		SDL_Color glow{20, 110, 50, 255}, ink{93, 255, 138, 255};
		drawText(_ren, tx + 1, ty + 1, l1, sc, glow); drawText(_ren, tx, ty, l1, sc, ink);
		drawText(_ren, tx + 1, ty + 7 * sc + 11, l2, sc, glow); drawText(_ren, tx, ty + 7 * sc + 10, l2, sc, ink);
		show();
		SDL_Delay(16);
	}
	restoreLogical(prevW, prevH);
}

// Text of any (fractional) size with the 5x7 font: the monitor glass is small.
static void drawTextF(SDL_Renderer *r, float x, float y, const std::string &t, float sc, SDL_Color c) {
	SDL_SetRenderDrawColor(r, c.r, c.g, c.b, 255);
	for (char ch : t) {
		int u = (unsigned char)ch;
		if (u >= 'a' && u <= 'z') u -= 32;
		if (u < 32 || u > 95) u = '?';
		const uint8_t *g = kFont5x7[u - 32];
		for (int col = 0; col < 5; col++)
			for (int row = 0; row < 7; row++)
				if (g[col] & (1 << row)) { SDL_FRect px{x + col * sc, y + row * sc, sc, sc}; SDL_RenderFillRectF(r, &px); }
		x += 6 * sc;
	}
}

bool SdlFrontend::computerScreen(const std::function<bool(ComputerState &)> &step, bool cancellable) {
	const int W = 640, H = 480;
	int prevW = 0, prevH = 0;
	currentLogical(prevW, prevH);
	hostLogical(W, H);
	SystemCursor cursorShown;
	const int kPicW = 68, kPicH = 55;   // the original picture: its monitor glass is x 29..47, y 8..22
	const SDL_Color navy{29, 44, 82, 255};
	SDL_Rect cancelB{W / 2 - 70, 420, 140, 34};
	ComputerState st;
	bool result = true, hover = false;
	const uint64_t t0 = SDL_GetTicks64();
	for (;;) {
		SDL_Event ev;
		bool stop = false;
		ctlPoll(); while (SDL_PollEvent(&ev)) {
			if (ev.type == SDL_QUIT) { _quit = true; applyLogicalSize(); throw QuitRequested(); }
			auto in = [&](int x, int y) { return x >= cancelB.x && x < cancelB.x + cancelB.w && y >= cancelB.y && y < cancelB.y + cancelB.h; };
			if (ev.type == SDL_MOUSEMOTION) hover = in(ev.motion.x, ev.motion.y);
			if (cancellable && ev.type == SDL_MOUSEBUTTONDOWN && ev.button.button == SDL_BUTTON_LEFT && in(ev.button.x, ev.button.y)) stop = true;
			if (cancellable && ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_ESCAPE) stop = true;
		}
		if (stop) { result = false; break; }
		if (step(st)) break;
		uint64_t now = SDL_GetTicks64();
		SDL_SetRenderDrawBlendMode(_ren, SDL_BLENDMODE_NONE);
		fill(_ren, SDL_Rect{0, 0, W, H}, SDL_Color{184, 208, 248, 255});
		frame(_ren, SDL_Rect{8, 8, W - 16, H - 16}, navy, 3);
		const int ph = 320, pw = ph * kPicW * 5 / (kPicH * 6);   // game pixels are 1:1.2
		const int px = (W - pw) / 2, py = 14;
		if (_computer) { SDL_Rect d{px, py, pw, ph}; SDL_RenderCopy(_ren, _computer, nullptr, &d); }
		const float sx = (float)pw / kPicW, sy = (float)ph / kPicH;
		SDL_Rect glass{px + (int)(29 * sx), py + (int)(8 * sy), (int)(19 * sx), (int)(15 * sy)};
		SDL_Color glow{20, 110, 50, 255}, ink{93, 255, 138, 255};
		// the word on the glass, as large as fits; a small bar (or dots) under it
		float gs = std::min(2.5f, (glass.w - 2) / (6.0f * std::max<size_t>(1, st.glass.size()) - 1));
		float tw = (6 * st.glass.size() - 1) * gs;
		float ty = glass.y + glass.h / 2.0f - 7 * gs - 2;
		drawTextF(_ren, glass.x + (glass.w - tw) / 2 + 1, ty + 1, st.glass, gs, glow);
		drawTextF(_ren, glass.x + (glass.w - tw) / 2, ty, st.glass, gs, ink);
		SDL_Rect mini{glass.x + 8, (int)(ty + 7 * gs + 6), glass.w - 16, 8};
		if (st.pct >= 0) {
			frame(_ren, mini, ink, 1);
			fill(_ren, SDL_Rect{mini.x + 2, mini.y + 2, (mini.w - 4) * std::min(100, st.pct) / 100, mini.h - 4}, ink);
		} else {
			int dots = (int)(((now - t0) / 350) % 4);
			drawTextF(_ren, mini.x + mini.w / 2.0f - 8, (float)mini.y, std::string((size_t)dots, '.'), 1.5f, ink);
		}
		// under the computer: what is happening, the big bar, the sizes
		centerText(_ren, W / 2, py + ph + 14, st.line, 2, navy);
		if (st.pct >= 0) {
			SDL_Rect bar{80, py + ph + 40, W - 160, 24};
			fill(_ren, bar, SDL_Color{16, 24, 62, 255});
			fill(_ren, SDL_Rect{bar.x, bar.y, bar.w * std::min(100, st.pct) / 100, bar.h}, kTeal);
			frame(_ren, bar, navy, 3);
		}
		if (!st.sub.empty()) centerText(_ren, W / 2, py + ph + (st.pct >= 0 ? 74 : 40), st.sub, 2, SDL_Color{60, 74, 120, 255});
		if (cancellable) {
			SDL_Color tc = tealButton(_ren, cancelB, hover);
			centerText(_ren, cancelB.x + cancelB.w / 2, cancelB.y + 10, "CANCEL", 2, tc);
		}
		show();
		SDL_Delay(16);
	}
	restoreLogical(prevW, prevH);
	return result;
}

int SdlFrontend::reconnectScreen(const std::function<void(ReconnectState &)> &refresh) {
	const int W = 640, H = 480;
	int prevW = 0, prevH = 0;
	currentLogical(prevW, prevH);
	hostLogical(W, H);
	SystemCursor cursorShown;
	const int kPicW = 68, kPicH = 55;   // the original picture: its monitor glass is x 29..47, y 8..22
	const SDL_Color navy{29, 44, 82, 255}, soft{60, 74, 120, 255}, glow{20, 110, 50, 255}, ink{93, 255, 138, 255};
	ReconnectState st;
	refresh(st);
	uint64_t lastRefresh = SDL_GetTicks64();
	const uint64_t t0 = lastRefresh;
	int sel = 0, chosen = -1;
	std::vector<SDL_Rect> btn;
	struct CtlMenuGone { std::string &m; std::string before; ~CtlMenuGone() { m = before; } } ctlMenuGone{_ctlMenu, _ctlMenu};
	while (chosen < 0) {
		const int nb = (int)st.buttons.size();
		auto last = [&]() { return std::max(0, nb - 1); };
		// buttons side by side under the text
		btn.clear();
		const int bw = 190, bh = 40, gap = 30;
		int bx = (W - (nb * bw + (nb - 1) * gap)) / 2;
		for (int i = 0; i < nb; i++) btn.push_back(SDL_Rect{bx + i * (bw + gap), 404, bw, bh});
		auto hit = [&](int x, int y) { for (int i = 0; i < nb; i++) if (x >= btn[i].x && x < btn[i].x + btn[i].w && y >= btn[i].y && y < btn[i].y + btn[i].h) return i; return -1; };
		ctlPoll();
		{   // control channel: the screen's text and buttons, and a button chosen by "pick"
			std::string m = "menu " + st.glass1 + " " + st.glass2 + "\n    " + st.line + "\n    " + st.sub + "\n";
			for (int i = 0; i < nb; i++) m += std::string(i == sel ? "> [" : "  [") + std::to_string(i) + "] " + st.buttons[i] + "\n";
			_ctlMenu = m;
			if (!_ctlPick.empty()) {
				std::string want = _ctlPick; _ctlPick.clear();
				auto low = [](std::string t) { for (auto &c : t) c = (char)tolower((unsigned char)c); return t; };
				for (int i = 0; i < nb; i++) if (low(st.buttons[i]).find(low(want)) != std::string::npos || want == std::to_string(i)) { chosen = i; break; }
			}
		}
		SDL_Event ev;
		while (chosen < 0 && SDL_PollEvent(&ev)) {
			if (ev.type == SDL_QUIT) { _quit = true; applyLogicalSize(); throw QuitRequested(); }
			if (ev.type == SDL_MOUSEMOTION) { int h = hit(ev.motion.x, ev.motion.y); if (h >= 0) sel = h; }
			if (ev.type == SDL_MOUSEBUTTONDOWN && ev.button.button == SDL_BUTTON_LEFT) { int h = hit(ev.button.x, ev.button.y); if (h >= 0) chosen = h; }
			if (ev.type == SDL_KEYDOWN) {
				SDL_Keycode k = ev.key.keysym.sym;
				if (k == SDLK_F11) { toggleFullscreen(); hostLogical(W, H); }
				else if (k == SDLK_ESCAPE) chosen = last();
				else if (k == SDLK_RETURN || k == SDLK_KP_ENTER || k == SDLK_SPACE) chosen = sel;
				else if (nb && (k == SDLK_RIGHT || k == SDLK_TAB || k == SDLK_DOWN)) sel = (sel + 1) % nb;
				else if (nb && (k == SDLK_LEFT || k == SDLK_UP)) sel = (sel + nb - 1) % nb;
			}
			if (ev.type == SDL_CONTROLLERDEVICEADDED || ev.type == SDL_CONTROLLERDEVICEREMOVED) padEvent(ev);
			if (ev.type == SDL_CONTROLLERBUTTONDOWN) {
				int b = ev.cbutton.button;
				if (b == SDL_CONTROLLER_BUTTON_A) chosen = sel;
				else if (b == SDL_CONTROLLER_BUTTON_B) chosen = last();
				else if (nb && b == SDL_CONTROLLER_BUTTON_DPAD_RIGHT) sel = (sel + 1) % nb;
				else if (nb && b == SDL_CONTROLLER_BUTTON_DPAD_LEFT) sel = (sel + nb - 1) % nb;
			}
		}
		if (chosen >= 0) break;
		uint64_t now = SDL_GetTicks64();
		if (now - lastRefresh >= 1000) { lastRefresh = now; refresh(st); if (sel >= (int)st.buttons.size()) sel = 0; continue; }
		SDL_SetRenderDrawBlendMode(_ren, SDL_BLENDMODE_NONE);
		fill(_ren, SDL_Rect{0, 0, W, H}, SDL_Color{184, 208, 248, 255});
		frame(_ren, SDL_Rect{8, 8, W - 16, H - 16}, navy, 3);
		const int ph = 290, pw = ph * kPicW * 5 / (kPicH * 6);   // game pixels are 1:1.2
		const int px = (W - pw) / 2, py = 16;
		if (_computer) { SDL_Rect d{px, py, pw, ph}; SDL_RenderCopy(_ren, _computer, nullptr, &d); }
		const float sx = (float)pw / kPicW, sy = (float)ph / kPicH;
		SDL_Rect glass{px + (int)(29 * sx), py + (int)(8 * sy), (int)(19 * sx), (int)(15 * sy)};
		glass.x += 6; glass.w -= 9;   // the dark of the glass starts right of the picture's x 29: keep the words off the bezel
		// two words on the glass, as large as both fit, the second one blinking like a terminal prompt
		size_t longest = std::max<size_t>(1, std::max(st.glass1.size(), st.glass2.size()));
		float gs = std::min(2.5f, (glass.w - 4) / (6.0f * longest - 1));
		float lineH = 7 * gs + 4 * gs;
		float ty = glass.y + (glass.h - (lineH + 7 * gs)) / 2.0f;
		auto glassLine = [&](const std::string &t, float y) {
			float tw = (6 * t.size() - 1) * gs, tx = glass.x + (glass.w - tw) / 2;
			drawTextF(_ren, tx + 1, y + 1, t, gs, glow);
			drawTextF(_ren, tx, y, t, gs, ink);
		};
		glassLine(st.glass1, ty);
		if (((now - t0) / 600) % 2 == 0) glassLine(st.glass2, ty + lineH);
		centerText(_ren, W / 2, py + ph + 18, st.line, 2, navy);
		if (!st.sub.empty()) centerText(_ren, W / 2, py + ph + 46, st.sub, 2, soft);
		for (int i = 0; i < nb; i++) {
			SDL_Color tc = tealButton(_ren, btn[i], i == sel);
			centerText(_ren, btn[i].x + btn[i].w / 2, btn[i].y + 13, st.buttons[i], 2, tc);
		}
		show();
		SDL_Delay(16);
	}
	restoreLogical(prevW, prevH);
	return chosen;
}

void SdlFrontend::newspaper(const std::vector<Edition> &editions) {
	const int W = 640, H = 480;
	int prevW = 0, prevH = 0;
	currentLogical(prevW, prevH);
	hostLogical(W, H);
	SystemCursor cursorShown;
	const SDL_Color paper{239, 233, 216, 255}, newsInk{29, 26, 22, 255}, faded{92, 84, 70, 255};
	const SDL_Rect page{36, 12, W - 72, H - 24};
	// the body as lines: {text, scale, colour}; the newest edition's items, then the earlier editions
	struct Line { std::string t; int sc; SDL_Color c; int gapBefore; };
	std::vector<Line> body;
	auto wrap = [&](const std::string &text, int sc, SDL_Color c, const std::string &bullet, int gap) {
		size_t room = (size_t)((page.w - 56) / (6 * sc)) - bullet.size();
		std::string t = text;
		bool first = true;
		while (!t.empty()) {
			size_t n = t.size() <= room ? t.size() : t.rfind(' ', room);
			if (n == std::string::npos || n == 0) n = std::min(room, t.size());
			body.push_back({(first ? bullet : std::string(bullet.size(), ' ')) + t.substr(0, n), sc, c, first ? gap : 0});
			t = n < t.size() ? t.substr(n + (t[n] == ' ' ? 1 : 0)) : "";
			first = false;
		}
	};
	if (!editions.empty()) for (auto &it : editions[0].items) wrap(it, 2, newsInk, "* ", 8);
	if (editions.size() > 1) {
		body.push_back({"EARLIER EDITIONS", 2, newsInk, 22});
		for (size_t e = 1; e < editions.size(); e++) {
			body.push_back({"VERSION " + editions[e].version + (editions[e].date.empty() ? "" : " - " + editions[e].date), 2, newsInk, 12});
			for (auto &it : editions[e].items) wrap(it, 2, faded, "- ", 4);
		}
	}
	const int top = page.y + 136, bottom = page.y + page.h - 56;
	int scroll = 0;
	auto lineH = [](const Line &l) { return l.sc * 7 + 5 + l.gapBefore; };
	int contentH = 0;
	for (auto &l : body) contentH += lineH(l);
	const int maxScroll = std::max(0, contentH - (bottom - top));
	SDL_Rect okB{page.x + page.w - 24 - 150, page.y + page.h - 46, 150, 34};
	bool done = false, hover = false;
	while (!done) {
		SDL_Event ev;
		ctlPoll(); while (SDL_PollEvent(&ev)) {
			if (ev.type == SDL_QUIT) { _quit = true; applyLogicalSize(); throw QuitRequested(); }
			auto in = [&](int x, int y) { return x >= okB.x && x < okB.x + okB.w && y >= okB.y && y < okB.y + okB.h; };
			if (ev.type == SDL_MOUSEMOTION) hover = in(ev.motion.x, ev.motion.y);
			if (ev.type == SDL_MOUSEBUTTONDOWN && ev.button.button == SDL_BUTTON_LEFT && in(ev.button.x, ev.button.y)) done = true;
			if (ev.type == SDL_MOUSEWHEEL) scroll -= ev.wheel.y * 24;
			if (ev.type == SDL_KEYDOWN) {
				SDL_Keycode k = ev.key.keysym.sym;
				if (k == SDLK_ESCAPE || k == SDLK_RETURN || k == SDLK_KP_ENTER || k == SDLK_SPACE) done = true;
				else if (k == SDLK_DOWN) scroll += 24;
				else if (k == SDLK_UP) scroll -= 24;
				else if (k == SDLK_PAGEDOWN) scroll += bottom - top - 24;
				else if (k == SDLK_PAGEUP) scroll -= bottom - top - 24;
				else if (k == SDLK_F11) { toggleFullscreen(); hostLogical(W, H); }
			}
		}
		scroll = std::max(0, std::min(scroll, maxScroll));
		drawBackdrop();
		SDL_SetRenderDrawBlendMode(_ren, SDL_BLENDMODE_BLEND);
		SDL_SetRenderDrawColor(_ren, 0, 0, 0, 115);
		SDL_Rect sh{page.x + 10, page.y + 10, page.w, page.h};
		SDL_RenderFillRect(_ren, &sh);
		fill(_ren, page, paper);
		frame(_ren, page, newsInk, 4);
		// masthead, double rule, date line, headline
		const std::string mast = "THE JONES GAZETTE";
		int ms = textW(mast, 4) <= page.w - 40 ? 4 : 3;
		centerText(_ren, W / 2, page.y + 16, mast, ms, newsInk);
		fill(_ren, SDL_Rect{page.x + 16, page.y + 52, page.w - 32, 3}, newsInk);
		fill(_ren, SDL_Rect{page.x + 16, page.y + 58, page.w - 32, 1}, newsInk);
		const Edition *cur = editions.empty() ? nullptr : &editions[0];
		std::string vtxt = cur ? "VERSION " + cur->version : "";
		boldText(_ren, page.x + 20, page.y + 64, vtxt, 2, newsInk);
		if (cur && !cur->date.empty()) centerText(_ren, page.x + page.w / 2 + 40, page.y + 64, cur->date, 2, newsInk);
		boldText(_ren, page.x + page.w - 20 - textW("FREE", 2), page.y + 64, "FREE", 2, newsInk);
		fill(_ren, SDL_Rect{page.x + 16, page.y + 80, page.w - 32, 2}, newsInk);
		centerText(_ren, W / 2, page.y + 94, "NEW VERSION HITS THE STREETS!", 2, newsInk);
		fill(_ren, SDL_Rect{page.x + 16, page.y + 120, page.w - 32, 1}, newsInk);
		// the articles, clipped to their column
		SDL_Rect clip{page.x + 8, top - 4, page.w - 16, bottom - top + 4};
		SDL_RenderSetClipRect(_ren, &clip);
		int y = top - scroll;
		for (auto &l : body) {
			y += l.gapBefore;
			if (y >= top - 4 && y + l.sc * 7 <= bottom) boldText(_ren, page.x + 28, y, l.t, l.sc, l.c);   // whole lines only
			y += l.sc * 7 + 5;
		}
		SDL_RenderSetClipRect(_ren, nullptr);
		fill(_ren, SDL_Rect{page.x + 16, bottom + 2, page.w - 32, 1}, newsInk);
		boldText(_ren, page.x + 24, page.y + page.h - 36, maxScroll ? "UP/DOWN: MORE NEWS" : "ESC > UPDATES > WHAT'S NEW", 2, faded);
		SDL_Color tc = tealButton(_ren, okB, true);
		if (hover) frame(_ren, SDL_Rect{okB.x - 3, okB.y - 3, okB.w + 6, okB.h + 6}, newsInk, 2);
		centerText(_ren, okB.x + okB.w / 2, okB.y + 10, "CONTINUE", 2, tc);
		show();
		SDL_Delay(16);
	}
	restoreLogical(prevW, prevH);
}

void SdlFrontend::drawBackdrop() {
	SDL_SetRenderDrawBlendMode(_ren, SDL_BLENDMODE_NONE);
	SDL_SetRenderDrawColor(_ren, 0, 0, 0, 255);
	SDL_RenderClear(_ren);
	SDL_Rect all{0, 0, 640, 480};
	SDL_RenderCopy(_ren, _board, nullptr, &all);
	SDL_SetRenderDrawBlendMode(_ren, SDL_BLENDMODE_BLEND);
	SDL_SetRenderDrawColor(_ren, 16, 20, 40, 115);   // dimmed so the panel stands out
	SDL_RenderFillRect(_ren, &all);
}

void SdlFrontend::drawAvatar(int i, int x, int y, int w, int h) {
	if (i < 0 || i > 3 || !_av[i]) return;
	SDL_Rect d{x, y, w, h};
	SDL_RenderCopy(_ren, _av[i], nullptr, &d);
}

static SDL_Color statusColor(const std::string &s) {
	return s.find("not") != std::string::npos || s.find("away") != std::string::npos ? SDL_Color{180, 40, 40, 255} : kGreen;
}

void SdlFrontend::menu(const std::string &title, const std::function<void(std::vector<MenuRow> &)> &build,
                       const std::function<bool(int, int)> &act, const std::function<int()> &tick) {
	const bool gs = gameStyle();
	const int W = 640, H = 480;
	int scale = 2, lineH = gs ? 24 : 20;   // game style grows both to fill the screen
	struct CtlMenuGone { std::string &m; std::string before; ~CtlMenuGone() { m = before; } } ctlMenuGone{_ctlMenu, _ctlMenu};
	hostLogical(W, H);
	SystemCursor cursorShown;
	std::vector<MenuRow> rows;
	std::vector<int> vis, cards;   // vis: display position -> row index (player cards are not list rows in game style)
	std::vector<int> orig;         // row index -> the build function's own row number (wrapped text adds rows)
	auto rebuild = [&]() {
		rows.clear(); vis.clear(); cards.clear(); orig.clear();
		_compact = false;   // the build function asks for the compact dialog each time
		build(rows);
		for (int i = 0; i < (int)rows.size(); i++) orig.push_back(i);
		// A long line of plain text (an error message, say) is wrapped at spaces onto rows of its own, not cut off at the
		// panel's edge (2026-12-25: "CANNOT REACH THE SERVER (COULDN'T CONNECT TO" lost its end).
		for (int i = 0; i < (int)rows.size(); i++) {
			MenuRow &r = rows[i];
			const int room = 520;   // the panel's text width at the smaller size
			if (r.selectable || r.avatar >= 0 || r.meter >= 0 || !r.value.empty() || textW(r.label, 2) <= room) continue;
			std::string line, rest = r.label;
			std::vector<std::string> parts;
			while (!rest.empty() && textW(rest, 2) > room) {
				size_t cut = rest.rfind(' ', room / 12);
				if (cut == std::string::npos || cut == 0) cut = room / 12;
				parts.push_back(rest.substr(0, cut));
				rest = rest.substr(rest[cut] == ' ' ? cut + 1 : cut);
			}
			parts.push_back(rest);
			r.label = parts[0];
			for (size_t k = 1; k < parts.size(); k++) {
				rows.insert(rows.begin() + i + (int)k, MenuRow{parts[k], "", false});
				orig.insert(orig.begin() + i + (int)k, orig[i]);
			}
			i += (int)parts.size() - 1;
		}
		for (int i = 0; i < (int)rows.size(); i++) (gs && rows[i].avatar >= 0 && !rows[i].selectable ? cards : vis).push_back(i);
	};
	rebuild();
	int sel = 0;
	while (sel < (int)vis.size() && !rows[vis[sel]].selectable) sel++;
	std::vector<SDL_Rect> btnRects;   // compact dialog: each displayed row's button (from the last frame), for the mouse
	// layout
	int top = 84, left = 60, panelY = 36;
	int stripH = 0;   // game style: height used by the player cards
	if (gs) { panelY = 12; top = 74; left = 84; }
	int maxVisible = 0;   // rows that fit; longer menus scroll
	int scroll = 0;
	bool done = false;
	uint64_t lastTick = 0;
	bool dragEnding = false;
	int holdDir = 0, dragRow = -1, dragPct = -1;   // meters: key held (-1 / +1), bar being dragged, its newest value
	uint64_t holdStart = 0, holdLast = 0;
	std::vector<SDL_Rect> bars;                    // meter bar of each displayed row (from the last frame), for the mouse
	while (!done) {
		SDL_Event ev;
		int delta = 0, clicked = -1;
		stripH = !gs || cards.empty() ? 0 : (cards.size() == 1 ? 70 : 158);
		const int listTop = top + stripH;
		if (gs) {
			int avail = H - 12 - 34 - listTop;
			lineH = std::max(20, std::min(58, avail / std::max(1, (int)vis.size())));
			scale = lineH >= 36 ? 3 : 2;
			if (scale == 3) {   // big text only when every row fits at that size; otherwise the smaller size with tighter rows
				// Values get a fixed allowance (a longer one is drawn smaller): choosing another device or setting must not
				// change the size of the whole screen.
				for (int vi : vis) if (textW(rows[vi].label, 3) + (rows[vi].value.empty() ? 0 : 150) > W - 48 - 48 - 24) { scale = 2; lineH = std::min(lineH, 30); break; }
			}
		}
		maxVisible = gs ? (H - 12 - 34 - listTop) / lineH : (H - top - 52) / lineH;
		if (tick && SDL_GetTicks64() - lastTick >= 100) {
			lastTick = SDL_GetTicks64();
			int t = tick();
			if (t == 2) done = true;
			else if (t == 1) { hostLogical(W, H); rebuild(); if (sel >= (int)vis.size()) sel = (int)vis.size() - 1; if (sel < 0) sel = 0; }
		}
		auto rowAt = [&](int y) { return (y - listTop + 4) / lineH + scroll; };
		const bool compact = gs && _compact;
		auto hitBtn = [&](int x, int y) {
			for (int i = 0; i < (int)btnRects.size() && i < (int)vis.size(); i++) {
				const SDL_Rect &b = btnRects[i];
				if (b.w > 0 && x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h && rows[vis[i]].selectable) return i;
			}
			return -1;
		};
		ctlPoll();
		{   // control channel: what this menu shows, and a row chosen by "pick <text>"
			std::string m = "menu " + title + "\n";
			for (int i = 0; i < (int)vis.size(); i++) {
				const MenuRow &r = rows[vis[i]];
				m += std::string(i == sel ? "> " : "  ") + (r.selectable ? "[" + std::to_string(i) + "] " : "    ") + r.label + (r.value.empty() ? "" : " = " + r.value) + "\n";
			}
			_ctlMenu = m;
			if (!_ctlPick.empty()) {
				std::string want = _ctlPick; _ctlPick.clear();
				auto low = [](std::string t) { for (auto &c : t) c = (char)tolower((unsigned char)c); return t; };
				for (int i = 0; i < (int)vis.size(); i++)
					if (rows[vis[i]].selectable && (low(rows[vis[i]].label).find(low(want)) != std::string::npos || want == std::to_string(i))) { sel = i; if (rows[vis[i]].meter < 0) { clicked = i; delta = 1; } break; }
			}
		}
		ctlPoll(); while (SDL_PollEvent(&ev)) {
			if (ev.type == SDL_QUIT) { _quit = true; applyLogicalSize(); throw QuitRequested(); }
			if (ev.type == SDL_MOUSEBUTTONUP && ev.button.button == SDL_BUTTON_LEFT) dragEnding = true;   // ends after this frame's drag value has been applied
			if (ev.type == SDL_MOUSEMOTION && dragRow >= 0 && dragRow < (int)bars.size() && (ev.motion.state & SDL_BUTTON_LMASK))
				dragPct = std::max(0, std::min(100, (ev.motion.x - bars[dragRow].x) * 100 / std::max(1, bars[dragRow].w)));
			if (compact && ev.type == SDL_MOUSEMOTION) { int r = hitBtn(ev.motion.x, ev.motion.y); if (r >= 0) sel = r; continue; }
			if (compact && ev.type == SDL_MOUSEBUTTONDOWN && ev.button.button == SDL_BUTTON_LEFT) { int r = hitBtn(ev.button.x, ev.button.y); if (r >= 0) { sel = r; clicked = r; delta = 1; } continue; }
			if (ev.type == SDL_MOUSEMOTION && dragRow < 0) {
				int r = rowAt(ev.motion.y);
				if (ev.motion.y >= listTop - 4 && r >= scroll && r < (int)vis.size() && r < scroll + maxVisible && rows[vis[r]].selectable) sel = r;
			}
			if (ev.type == SDL_MOUSEWHEEL) scroll -= ev.wheel.y * 2;
			if (ev.type == SDL_MOUSEBUTTONDOWN && ev.button.button == SDL_BUTTON_LEFT) {
				int r = rowAt(ev.button.y);
				bool onBar = false;
				for (int i = 0; i < (int)bars.size() && i < (int)vis.size(); i++)
					if (rows[vis[i]].meter >= 0 && i >= scroll && i < scroll + maxVisible && ev.button.x >= bars[i].x - 6 && ev.button.x <= bars[i].x + bars[i].w + 6 && ev.button.y >= bars[i].y - 8 && ev.button.y <= bars[i].y + bars[i].h + 8) {
						onBar = true; sel = i; dragRow = i;
						dragPct = std::max(0, std::min(100, (ev.button.x - bars[i].x) * 100 / std::max(1, bars[i].w)));
					}
				if (onBar) {}
				else if (ev.button.y >= listTop - 4 && r >= scroll && r < (int)vis.size() && r < scroll + maxVisible && rows[vis[r]].selectable) {
					sel = r;
					if (rows[vis[r]].meter < 0) { clicked = r; delta = 1; }   // clicking a meter's label does nothing: drag the bar
				}
			}
			if (ev.type == SDL_KEYDOWN) {
				SDL_Keycode k = ev.key.keysym.sym;
				int n = (int)vis.size();
				if (k == SDLK_F11) { toggleFullscreen(); hostLogical(W, H); }
				else if (k == SDLK_ESCAPE || k == SDLK_F6) done = true;
				else if (n == 0) {}
				else if (compact && (k == SDLK_RIGHT || k == SDLK_d || k == SDLK_TAB)) { int guard = n; do sel = (sel + 1) % n; while (!rows[vis[sel]].selectable && guard-- > 0); }
				else if (compact && (k == SDLK_LEFT || k == SDLK_a)) { int guard = n; do sel = (sel + n - 1) % n; while (!rows[vis[sel]].selectable && guard-- > 0); }
				else if (k == SDLK_DOWN) { holdDir = 0; int guard = n; do sel = (sel + 1) % n; while (!rows[vis[sel]].selectable && guard-- > 0); }
				else if (k == SDLK_UP) { holdDir = 0; int guard = n; do sel = (sel + n - 1) % n; while (!rows[vis[sel]].selectable && guard-- > 0); }
				else if (k == SDLK_LEFT || k == SDLK_a || k == SDLK_RIGHT || k == SDLK_d) {
					int dir = (k == SDLK_LEFT || k == SDLK_a) ? -1 : 1;
					if (rows[vis[sel]].meter >= 0) {   // meters: 1 % per press, speeding up while the key stays down (see below)
						if (!ev.key.repeat) { delta = dir; clicked = sel; holdDir = dir; holdStart = holdLast = SDL_GetTicks64(); }
					} else { delta = dir; clicked = sel; }
				}
				else if (k == SDLK_RETURN || k == SDLK_KP_ENTER || k == SDLK_SPACE) { if (rows[vis[sel]].meter < 0) { delta = 1; clicked = sel; } }
			}
		}
		if (holdDir && !done && sel < (int)vis.size() && rows[vis[sel]].meter >= 0) {
			const Uint8 *ks = SDL_GetKeyboardState(nullptr);
			bool down = holdDir < 0 ? (ks[SDL_SCANCODE_LEFT] || ks[SDL_SCANCODE_A]) : (ks[SDL_SCANCODE_RIGHT] || ks[SDL_SCANCODE_D]);
			uint64_t now = SDL_GetTicks64();
			if (!down) holdDir = 0;
			else if (clicked < 0 && now - holdStart > 350 && now - holdLast >= 45) {   // after a short pause: 1, 2, 3 ... up to 10 % per step
				int step = (int)std::min<uint64_t>(10, 1 + (now - holdStart - 350) / 300);
				delta = holdDir * step; clicked = sel; holdLast = now;
			}
		} else holdDir = 0;
		if (dragRow >= 0 && dragPct >= 0 && dragRow < (int)vis.size()) { delta = dragPct - rows[vis[dragRow]].meter; dragPct = -1; if (delta != 0) clicked = dragRow; }
		if (dragEnding) { dragRow = -1; dragEnding = false; }
		if (clicked >= 0 && clicked < (int)vis.size() && act(orig[vis[clicked]], delta)) done = true;
		if (clicked >= 0) hostLogical(W, H);   // display changes reset the logical size
		if (clicked >= 0 && !done) { rebuild(); if (sel >= (int)vis.size()) sel = 0; }
		int visible = std::min((int)vis.size(), maxVisible);
		if (sel < scroll) scroll = sel;
		if (sel >= scroll + visible) scroll = sel - visible + 1;
		scroll = std::max(0, std::min(scroll, (int)vis.size() - visible));
		if (compact) {   // small dialog in the middle of the board, like the update screens
			drawBackdrop();
			SDL_SetRenderDrawBlendMode(_ren, SDL_BLENDMODE_BLEND);
			int PW = 480;
			{   // wider when the buttons need it (up to most of the screen)
				int need = 48 - 14;
				for (int i = 0; i < (int)vis.size(); i++) if (rows[vis[i]].selectable) need += textW(rows[vis[i]].label, 2) + 36 + 14;
				PW = std::max(PW, std::min(600, need));
			}
			const int inner = PW - 48;
			std::vector<std::string> lines;   // the text rows, wrapped
			std::vector<int> btns;
			for (int i = 0; i < (int)vis.size(); i++) {
				if (rows[vis[i]].selectable) { btns.push_back(i); continue; }
				std::string t = rows[vis[i]].label;
				size_t room = (size_t)(inner / 12);
				while (t.size() > room) { size_t sp = t.rfind(' ', room); if (sp == std::string::npos || sp == 0) sp = room; lines.push_back(t.substr(0, sp)); t = t.substr(sp + (t[sp] == ' ' ? 1 : 0)); }
				lines.push_back(t);
			}
			int rowW = 0;
			for (int i : btns) rowW += textW(rows[vis[i]].label, 2) + 36;
			rowW += 14 * std::max(0, (int)btns.size() - 1);
			const bool side = rowW <= inner;
			const int bh = 38, textH = (int)lines.size() * 24;
			const int btnH = side ? bh : (int)btns.size() * (bh + 10) - 10;
			const int PH = kTitleH + 18 + textH + (lines.empty() ? 0 : 14) + btnH + 18 + 30;
			SDL_Rect panel{(W - PW) / 2, std::max(8, 200 - PH / 2), PW, PH};
			panelBox(_ren, panel);
			int y = titleBar(_ren, panel, title) + 18;
			for (size_t k = 0; k < lines.size(); k++) {
				std::string lo = lines[k];
				for (char &c : lo) c = (char)tolower((unsigned char)c);
				bool bad = false;   // error messages in red
				for (const char *w : {"did not", "could not", "cannot", "expired", "wrong", "invalid", "taken", "too ", "failed", "error"}) if (lo.find(w) != std::string::npos) bad = true;
				boldText(_ren, panel.x + 24, y + (int)k * 24, lines[k], 2, bad ? kRed : kInk);
			}
			y += textH + (lines.empty() ? 0 : 14);
			btnRects.assign(vis.size(), SDL_Rect{0, 0, 0, 0});
			int bx = panel.x + 24 + (side ? (inner - rowW) / 2 : 0);
			for (int i : btns) {
				int w = side ? textW(rows[vis[i]].label, 2) + 36 : inner;
				SDL_Rect b{bx, y, w, bh};
				btnRects[i] = b;
				SDL_Color tc = tealButton(_ren, b, i == sel);
				centerText(_ren, b.x + b.w / 2, b.y + (bh - 14) / 2, rows[vis[i]].label, 2, tc);
				if (side) bx += w + 14; else y += bh + 10;
			}
			centerText(_ren, panel.x + panel.w / 2, panel.y + panel.h - 28, "ARROWS PICK  ENTER OK  ESC BACK", 2, kGrey);
			show();
			SDL_Delay(16);
			continue;
		}
		if (gs) {
			drawBackdrop();
			SDL_SetRenderDrawBlendMode(_ren, SDL_BLENDMODE_BLEND);
			SDL_Rect panel{24, panelY, W - 48, H - 12 - panelY};   // nearly the whole screen
			panelBox(_ren, panel);
			titleBar(_ren, panel, title);
			if (cards.size() == 1) {   // compact: your own portrait and name beside the title area
				const MenuRow &c = rows[cards[0]];
				drawAvatar(c.avatar, left, top - 6, 27, 64);
				boldText(_ren, left + 40, top + 10, c.label, 2, kInk);
				boldText(_ren, left + 40, top + 34, c.value, 2, statusColor(c.value));
			} else if (cards.size() >= 2) {
				int n = (int)cards.size(), cw = 120, gap = 8, x0 = W / 2 - (n * cw + (n - 1) * gap) / 2;
				for (int k = 0; k < n; k++) {
					const MenuRow &c = rows[cards[k]];
					SDL_Rect cr{x0 + k * (cw + gap), top - 6, cw, 154};
					fill(_ren, cr, kCard);
					frame(_ren, cr, kInk, 2);
					drawAvatar(c.avatar, cr.x + (cw - 45) / 2, cr.y + 4, 45, 116);
					std::string nm = c.label.size() > 19 ? c.label.substr(0, 19) : c.label;
					centerText(_ren, cr.x + cw / 2, cr.y + 124, nm, 1, kInk);
					drawText(_ren, cr.x + (cw - textW(c.value, 1)) / 2, cr.y + 137, c.value, 1, statusColor(c.value));
				}
			}
			const int bx = panel.x + 24, bw = panel.w - 48;
			bars.assign(vis.size(), SDL_Rect{0, 0, 0, 0});
			int meterLabelW = 0;
			for (int i = 0; i < (int)vis.size(); i++) if (rows[vis[i]].meter >= 0) meterLabelW = std::max(meterLabelW, textW(rows[vis[i]].label, scale));
			for (int i = scroll; i < (int)vis.size() && i < scroll + visible; i++) {
				const MenuRow &row = rows[vis[i]];
				int y = listTop + (i - scroll) * lineH;
				if (row.selectable) {
					SDL_Rect b{bx, y - 2, bw, lineH - 4};
					SDL_Color tc = tealButton(_ren, b, i == sel);
					int ty = b.y + (b.h - 7 * scale) / 2;
					if (row.meter >= 0) {   // label, a solid bar you can drag, and the number
						boldText(_ren, b.x + 10, ty, row.label, scale, tc);
						std::string pct = std::to_string(row.meter) + "%";
						int pw = textW("100%", scale);
						SDL_Rect bar{b.x + 10 + meterLabelW + 24, b.y + b.h / 2 - 8, b.w - (10 + meterLabelW + 24) - pw - 34, 16};
						bars[i] = bar;
						fill(_ren, bar, SDL_Color{235, 245, 235, 255});
						SDL_Rect on{bar.x, bar.y, bar.w * row.meter / 100, bar.h};
						fill(_ren, on, SDL_Color{30, 140, 80, 255});
						frame(_ren, bar, kInk, 2);
						SDL_Rect knob{bar.x + bar.w * row.meter / 100 - 4, bar.y - 4, 8, bar.h + 8};
						fill(_ren, knob, i == sel ? kCream : kInk);
						if (i == sel) frame(_ren, knob, kInk, 2);
						boldText(_ren, b.x + b.w - 10 - textW(pct, scale), ty, pct, scale, tc);
					}
					else if (row.value.empty()) centerText(_ren, b.x + b.w / 2, ty, row.label, scale, tc);
					else {
						boldText(_ren, b.x + 10, ty, row.label, scale, tc);
						int vs = std::min(scale, 2);   // one size for every value (a long one is shown smaller rather than cut off)
						while (vs > 1 && textW(row.label, scale) + textW(row.value, vs) + 40 > b.w - 20) vs--;
						size_t room = (size_t)((b.w - 20 - textW(row.label, scale) - 20) / (6 * vs));
						std::string v = row.value.size() > room ? row.value.substr(0, room) : row.value;
						boldText(_ren, b.x + b.w - 10 - textW(v, vs), b.y + (b.h - 7 * vs) / 2, v, vs, i == sel ? kCream : kGreen);
					}
				} else {
					size_t room = (size_t)(bw / (6 * scale));
					boldText(_ren, bx + 4, y + 1, row.label.size() > room ? row.label.substr(0, room) : row.label, scale, kInk);
				}
			}
			if (scroll > 0) drawText(_ren, panel.x + panel.w - 90, panelY + kTitleH + 2, "MORE ^", 1, kRed);
			if (scroll + visible < (int)vis.size()) drawText(_ren, panel.x + panel.w - 90, panel.y + panel.h - 22, "MORE v", 1, kRed);
			bool onMeter = sel < (int)vis.size() && rows[vis[sel]].meter >= 0;
			if (onMeter) boldText(_ren, panel.x + 24, panel.y + panel.h - 22, "DRAG THE BAR   ARROWS OR A / D: 1%   HOLD TO SPEED UP   ESC BACK", 1, kGrey);
			else centerText(_ren, panel.x + panel.w / 2, panel.y + panel.h - 24, "UP/DOWN SELECT  ENTER CHOOSE  ESC BACK", 2, kGrey);
			show();
			SDL_Delay(16);
			continue;
		}
		// plain overlay: frozen game picture, dimmed, then the panel
		SDL_SetRenderDrawColor(_ren, 0, 0, 0, 255);
		SDL_RenderClear(_ren);
		SDL_Rect all{0, 0, W, H};
		SDL_RenderCopy(_ren, _tex, nullptr, &all);
		SDL_SetRenderDrawBlendMode(_ren, SDL_BLENDMODE_BLEND);
		SDL_SetRenderDrawColor(_ren, 0, 0, 0, 170);
		SDL_RenderFillRect(_ren, &all);
		SDL_Rect panel{left - 24, 36, W - 2 * (left - 24), top - 36 + visible * lineH + 40};
		SDL_SetRenderDrawColor(_ren, 20, 26, 48, 235);
		SDL_RenderFillRect(_ren, &panel);
		SDL_SetRenderDrawColor(_ren, 120, 150, 230, 255);
		SDL_RenderDrawRect(_ren, &panel);
		drawText(_ren, left, 52, title, 3, SDL_Color{255, 220, 120, 255});
		for (size_t i = (size_t)scroll; i < vis.size() && (int)i < scroll + visible; i++) {
			const MenuRow &row = rows[vis[i]];
			int y = top + ((int)i - scroll) * lineH;
			if ((int)i == sel) {
				SDL_Rect hl{left - 10, y - 4, W - 2 * (left - 10), lineH};
				SDL_SetRenderDrawColor(_ren, 60, 90, 180, 255);
				SDL_RenderFillRect(_ren, &hl);
			}
			SDL_Color c = row.selectable ? SDL_Color{240, 240, 240, 255} : SDL_Color{150, 160, 190, 255};
			drawText(_ren, left, y, row.label, scale, c);
			if (!row.value.empty()) {
				size_t room = (size_t)((W - 2 * left) / (6 * scale)) - row.label.size() - 2;   // keep clear of the label
				std::string v = row.value.size() > room ? row.value.substr(0, room) : row.value;
				int w = (int)v.size() * 6 * scale;
				drawText(_ren, W - left - w, y, v, scale, SDL_Color{150, 230, 150, 255});
			}
		}
		if (scroll > 0) drawText(_ren, W - left - 60, 56, "MORE ^", 1, SDL_Color{255, 220, 120, 255});
		if (scroll + visible < (int)vis.size()) drawText(_ren, W - left - 60, panel.y + panel.h - 24, "MORE v", 1, SDL_Color{255, 220, 120, 255});
		drawText(_ren, left, panel.y + panel.h - 24, "UP/DOWN SELECT  ENTER/CLICK CHANGE  ESC CLOSE", 1, SDL_Color{170, 180, 210, 255});
		show();
		SDL_Delay(16);
	}
	applyLogicalSize();
	// Put the game picture back on screen right away (a still screen would otherwise keep showing the menu).
	SDL_SetRenderDrawBlendMode(_ren, SDL_BLENDMODE_NONE);
	dirtyFrame();
	_start = (int64_t)SDL_GetTicks64() - (int64_t)_lastTicks * 1000 / 60;   // pacing resumes from the game clock: no "catching up" the time spent in the menu, and no waiting out the whole game's time either
}

int SdlFrontend::pickAvatar(const std::string &title, int current) {
	const int W = 640, H = 480;
	int prevW = 0, prevH = 0;
	currentLogical(prevW, prevH);
	hostLogical(W, H);
	SystemCursor cursorShown;
	int sel = current < 0 || current > 3 ? 0 : current, result = -2;
	const int cw = 112, gap = 12, x0 = W / 2 - (4 * cw + 3 * gap) / 2, cy = 92, ch = 230;
	SDL_Rect okB{W / 2 - 150, 336, 130, 28}, cancelB{W / 2 + 20, 336, 130, 28};
	while (result == -2) {
		SDL_Event ev;
		ctlPoll(); while (SDL_PollEvent(&ev)) {
			if (ev.type == SDL_QUIT) { _quit = true; applyLogicalSize(); throw QuitRequested(); }
			auto inside = [](SDL_Rect r, int x, int y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; };
			if (ev.type == SDL_MOUSEBUTTONDOWN && ev.button.button == SDL_BUTTON_LEFT) {
				int mx = ev.button.x, my = ev.button.y;
				for (int i = 0; i < 4; i++) if (inside(SDL_Rect{x0 + i * (cw + gap), cy, cw, ch}, mx, my)) sel = i;
				if (inside(okB, mx, my)) result = sel;
				if (inside(cancelB, mx, my)) result = -1;
			}
			if (ev.type == SDL_KEYDOWN) {
				SDL_Keycode k = ev.key.keysym.sym;
				if (k == SDLK_F11) { toggleFullscreen(); hostLogical(W, H); }
				else if (k == SDLK_ESCAPE) result = -1;
				else if (k == SDLK_LEFT) sel = (sel + 3) % 4;
				else if (k == SDLK_RIGHT) sel = (sel + 1) % 4;
				else if (k >= SDLK_1 && k <= SDLK_4) sel = k - SDLK_1;
				else if (k == SDLK_RETURN || k == SDLK_KP_ENTER) result = sel;
			}
		}
		drawBackdrop();
		SDL_SetRenderDrawBlendMode(_ren, SDL_BLENDMODE_BLEND);
		SDL_Rect panel{50, 20, W - 100, 380};
		panelBox(_ren, panel);
		titleBar(_ren, panel, title);
		for (int i = 0; i < 4; i++) {
			SDL_Rect cr{x0 + i * (cw + gap), cy, cw, ch};
			fill(_ren, cr, kCard);
			frame(_ren, cr, kInk, 2);
			if (i == sel) { SDL_Rect o{cr.x - 4, cr.y - 4, cr.w + 8, cr.h + 8}; frame(_ren, o, kTeal, 4); }
			drawAvatar(i, cr.x + (cw - 90) / 2, cr.y + 6, 90, 218);
		}
		centerText(_ren, okB.x + okB.w / 2, okB.y + 7, "CHOOSE", 2, tealButton(_ren, okB, true));
		centerText(_ren, cancelB.x + cancelB.w / 2, cancelB.y + 7, "CANCEL", 2, tealButton(_ren, cancelB, false));
		centerText(_ren, panel.x + panel.w / 2, panel.y + panel.h - 26, "ARROWS PICK  ENTER CHOOSE  ESC CANCEL", 2, kGrey);
		show();
		SDL_Delay(16);
	}
	restoreLogical(prevW, prevH);
	return result;
}

bool SdlFrontend::prompt(const std::string &title, const std::string &label, std::string &value, bool secret, size_t maxLen) {
	const int W = 640, H = 480;
	const bool gs = gameStyle();
	int prevW = 0, prevH = 0;
	currentLogical(prevW, prevH);
	hostLogical(W, H);
	SDL_StartTextInput();
	std::string text = value;
	bool ok = false, done = false;
	while (!done) {
		SDL_Event ev;
		ctlPoll(); while (SDL_PollEvent(&ev)) {
			if (ev.type == SDL_QUIT) { SDL_StopTextInput(); _quit = true; applyLogicalSize(); throw QuitRequested(); }
			if (ev.type == SDL_TEXTINPUT) {
				for (const char *c = ev.text.text; *c; c++)
					if ((unsigned char)*c >= 32 && (unsigned char)*c < 127 && text.size() < maxLen) text += *c;
			}
			if (ev.type == SDL_KEYDOWN) {
				SDL_Keycode k = ev.key.keysym.sym;
				if (k == SDLK_F11) { toggleFullscreen(); hostLogical(W, H); }
				else if (k == SDLK_ESCAPE) done = true;
				else if (k == SDLK_RETURN || k == SDLK_KP_ENTER) { ok = true; done = true; }
				else if (k == SDLK_BACKSPACE && !text.empty()) text.pop_back();
				else if (k == SDLK_v && (ev.key.keysym.mod & KMOD_CTRL)) {
					if (char *clip = SDL_GetClipboardText()) {
						for (const char *c = clip; *c; c++) if ((unsigned char)*c >= 32 && (unsigned char)*c < 127 && text.size() < maxLen) text += *c;
						SDL_free(clip);
					}
				}
			}
		}
		if (gs) drawBackdrop();
		else {
			SDL_SetRenderDrawColor(_ren, 0, 0, 0, 255);
			SDL_RenderClear(_ren);
			SDL_Rect all{0, 0, W, H};
			SDL_RenderCopy(_ren, _tex, nullptr, &all);
		}
		SDL_SetRenderDrawBlendMode(_ren, SDL_BLENDMODE_BLEND);
		std::vector<std::string> logLines = _promptLog ? _promptLog() : std::vector<std::string>();
		const bool withLog = gs && _promptLog;
		SDL_Rect box = withLog ? SDL_Rect{60, H - 86, W - 120, 28} : SDL_Rect{60, 232, W - 120, 28};
		size_t room = (size_t)((box.w - 16) / 12) - 1;
		std::string shown = secret ? std::string(text.size(), '*') : text;
		if (shown.size() > room) shown = shown.substr(shown.size() - room);
		if ((SDL_GetTicks64() / 500) % 2 == 0) shown += "_";
		if (withLog) {   // the chat so far above the line being typed, newest at the bottom
			SDL_Rect panel{36, 14, W - 72, H - 28};
			panelBox(_ren, panel);
			titleBar(_ren, panel, title);
			const int lineH = 22, top = 76, bottom = box.y - 12;
			int fit = (bottom - top) / lineH;
			size_t from = (int)logLines.size() > fit ? logLines.size() - fit : 0;
			if (logLines.empty()) boldText(_ren, 60, top, "NOTHING SAID YET.", 2, kGrey);
			for (size_t i = from; i < logLines.size(); i++) boldText(_ren, 60, top + (int)(i - from) * lineH, logLines[i], 2, kInk);
			fill(_ren, box, SDL_Color{255, 255, 255, 255});
			frame(_ren, box, kInk, 2);
			boldText(_ren, box.x + 8, box.y + 7, shown, 2, kInk);
			boldText(_ren, 60, box.y + 36, "ENTER SEND   ESC CANCEL", 1, kGrey);
		} else if (gs) {
			SDL_Rect panel{36, 140, W - 72, 164};
			panelBox(_ren, panel);
			titleBar(_ren, panel, title);
			boldText(_ren, 60, 206, label, 2, kInk);
			fill(_ren, box, SDL_Color{255, 255, 255, 255});
			frame(_ren, box, kInk, 2);
			boldText(_ren, box.x + 8, box.y + 7, shown, 2, kInk);
			boldText(_ren, 60, 278, "ENTER OK   ESC CANCEL", 1, kGrey);
		} else {
			SDL_SetRenderDrawColor(_ren, 0, 0, 0, 170);
			SDL_Rect all{0, 0, W, H};
			SDL_RenderFillRect(_ren, &all);
			SDL_Rect panel{36, 150, W - 72, 150};
			SDL_SetRenderDrawColor(_ren, 20, 26, 48, 240);
			SDL_RenderFillRect(_ren, &panel);
			SDL_SetRenderDrawColor(_ren, 120, 150, 230, 255);
			SDL_RenderDrawRect(_ren, &panel);
			drawText(_ren, 60, 166, title, 3, SDL_Color{255, 220, 120, 255});
			drawText(_ren, 60, 206, label, 2, SDL_Color{200, 210, 240, 255});
			SDL_SetRenderDrawColor(_ren, 8, 10, 24, 255);
			SDL_RenderFillRect(_ren, &box);
			SDL_SetRenderDrawColor(_ren, 90, 120, 200, 255);
			SDL_RenderDrawRect(_ren, &box);
			drawText(_ren, box.x + 8, box.y + 6, shown, 2, SDL_Color{240, 240, 240, 255});
			drawText(_ren, 60, 272, "ENTER OK   ESC CANCEL", 1, SDL_Color{170, 180, 210, 255});
		}
		show();
		SDL_Delay(16);
	}
	SDL_StopTextInput();
	restoreLogical(prevW, prevH);
	if (ok) value = text;
	return ok;
}

void SdlFrontend::present(const uint8_t *screen, const Palette &pal) {
	log::beat();
	if (_turbo) {   // fast-forwarding: show a frame only now and then
		uint64_t now = SDL_GetTicks64();
		if (now - _lastShown < 100) return;
		_lastShown = now;
	}
	uint32_t lut[256];
	for (int i = 0; i < 256; i++) lut[i] = 0xff000000u | (pal.r[i] << 16) | (pal.g[i] << 8) | pal.b[i];
	for (size_t i = 0; i < _rgb.size(); i++) _rgb[i] = lut[screen[i]];
	SDL_UpdateTexture(_tex, nullptr, _rgb.data(), kScreenW * 4);
	presentCrt();
}

void SdlFrontend::applyLogicalSize() {
	SDL_RenderSetLogicalSize(_ren, 0, 0);   // the display module draws at the window's real resolution
}

void SdlFrontend::applyDisplay() {
	crt_set_look(_crtMode == 2 ? CRT_LOOK_STRONG : CRT_LOOK_NORMAL);
	crt_set_style(_crtMode == 0 ? CRT_STYLE_SHARP : CRT_STYLE_CRT);
	crt_set_integer(_crtMode == 0);                      // Sharp keeps every pixel the same size
	crt_set_aspect(_square ? 1.0f : 1.0f / 1.2f);        // the original 320x200 mode was shown on a 4:3 monitor
	crt_set_scale(_scaleSel);
	if (_ren) { applyLogicalSize(); dirtyFrame(); }
}

static const char *kFilterNames[] = {"Sharp", "CRT", "CRT strong"};

void SdlFrontend::setCrt(int mode) {
	_crtMode = mode < 0 || mode > 2 ? 0 : mode;
	applyDisplay();
	setTitle(std::string("Jones in the Fast Lane - display: ") + kFilterNames[_crtMode]);
}

void SdlFrontend::setScale(int k) { _scaleSel = k >= 2 && k <= 6 ? k : 0; applyDisplay(); }
void SdlFrontend::setSquare(bool on) { _square = on; applyDisplay(); }

int SdlFrontend::maxScale() const {
	int dw = 0, dh = 0;
	if (_ren) SDL_GetRendererOutputSize(_ren, &dw, &dh);
	double par = _square ? 1.0 : 1.0 / 1.2;
	int m = (int)std::min(dw / (kScreenW * par), (double)dh / kScreenH);
	return std::max(1, std::min(6, m));
}

void SdlFrontend::stepScale(int dir) {
	int max = maxScale();
	std::vector<int> opts{0};
	for (int k = 2; k <= max; k++) opts.push_back(k);
	int n = (int)opts.size(), i = 0;
	for (int j = 0; j < n; j++) if (opts[j] == _scaleSel) i = j;
	if (_scaleSel > max) i = dir > 0 ? n - 1 : 0;   // saved size no longer fits
	_scaleSel = opts[((i + dir) % n + n) % n];
	applyDisplay();
	setTitle(std::string("Jones in the Fast Lane - scale: ") + (_scaleSel ? std::to_string(_scaleSel) + "x" : "auto"));
}

void SdlFrontend::toggleFullscreen() {
	if (!_win) return;
	bool fs = SDL_GetWindowFlags(_win) & SDL_WINDOW_FULLSCREEN_DESKTOP;
	int rc = SDL_SetWindowFullscreen(_win, fs ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
	LOGI("fullscreen %s -> rc %d%s%s", fs ? "off" : "on", rc, rc ? " " : "", rc ? SDL_GetError() : "");
	dirtyFrame();
}

void SdlFrontend::dirtyFrame() { presentCrt(); }

void SdlFrontend::presentCrt() {
	if (SDL_GetRenderTarget(_ren)) { SDL_SetRenderTarget(_ren, nullptr); _hostOn = false; }
	// The game's picture is drawn at the window's real size, and its mouse mapping (toGame) expects window points. A
	// host screen's 640x480 logical size left behind (a menu closed in a way that put back the wrong size) would make
	// SDL hand us 640x480 points instead, and the pointer would only cover part of the picture: put it back.
	{
		int lw = 0, lh = 0;
		SDL_RenderGetLogicalSize(_ren, &lw, &lh);
		if (lw || lh) { SDL_RenderSetLogicalSize(_ren, 0, 0); LOGI("game screen: a menu's %dx%d mouse mapping was left on; put back", lw, lh); }
	}
	int dw = 0, dh = 0;
	SDL_GetRendererOutputSize(_ren, &dw, &dh);
	if (dw < 2 || dh < 2) return;
	SDL_Texture *t = nullptr;
	if (!crt_gpu_failed()) t = (SDL_Texture *)crt_gpu_render(_ren, _rgb.data(), kScreenW, kScreenH, dw, dh, false);
	if (!t) {   // no OpenGL shader path: use the CPU filter
		_crtOut.resize((size_t)dw * dh);
		crt_render(_crtOut.data(), dw, dh, _rgb.data(), kScreenW, kScreenH, false);
		if (!_crtTex || _crtTexW != dw || _crtTexH != dh) {
			if (_crtTex) SDL_DestroyTexture(_crtTex);
			_crtTex = SDL_CreateTexture(_ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, dw, dh);
			_crtTexW = dw; _crtTexH = dh;
		}
		if (!_crtTex) return;
		SDL_UpdateTexture(_crtTex, nullptr, _crtOut.data(), dw * 4);
		t = _crtTex;
	}
	SDL_SetRenderDrawColor(_ren, 0, 0, 0, 255);
	SDL_RenderClear(_ren);
	SDL_RenderCopy(_ren, t, nullptr, nullptr);
	show();
}

// The window and its picture can change size at different moments (leaving fullscreen: the window shrinks first, or
// last, depending on the system), and SDL works out its mouse mapping for host screens only when it is told the
// window changed. So every present compares both sizes with the last ones seen and, when either moved, tells SDL
// again (a size-changed event it handles itself: the window-to-picture ratio and the 640x480 letterbox).
void SdlFrontend::syncWindowSize() {
	int ww = 0, wh = 0, dw = 0, dh = 0;
	SDL_GetWindowSize(_win, &ww, &wh);
	SDL_GetRendererOutputSize(_ren, &dw, &dh);
	if (ww == _seenWinW && wh == _seenWinH && dw == _seenOutW && dh == _seenOutH) return;
	bool first = _seenWinW == 0;
	_seenWinW = ww; _seenWinH = wh; _seenOutW = dw; _seenOutH = dh;
	if (first || ww <= 0 || wh <= 0) return;
	LOGI("window now %dx%d, picture %dx%d: mouse mapping updated", ww, wh, dw, dh);
	SDL_Event e{};
	e.type = SDL_WINDOWEVENT;
	e.window.event = SDL_WINDOWEVENT_SIZE_CHANGED;
	e.window.windowID = SDL_GetWindowID(_win);
	e.window.data1 = ww; e.window.data2 = wh;
	SDL_PushEvent(&e);
}

void SdlFrontend::toGame(int wx, int wy, int &gx, int &gy) const {
	{
		int dw = 0, dh = 0, ww = 0, wh = 0;
		SDL_GetRendererOutputSize(_ren, &dw, &dh);
		SDL_GetWindowSize(_win, &ww, &wh);
		if (ww > 0 && wh > 0 && dw > 0 && dh > 0 && (ww != dw || wh != dh)) {   // mouse in window points, picture in pixels
			wx = (int)((long long)wx * dw / ww);
			wy = (int)((long long)wy * dh / wh);
		}
		float sx = 0, sy = 0;
		if (!crt_map_point(dw, dh, kScreenW, kScreenH, false, (float)wx, (float)wy, &sx, &sy)) {
			int x0, y0, w, h;   // outside the picture: clamp to its edge
			crt_fit_rect(dw, dh, kScreenW, kScreenH, &x0, &y0, &w, &h);
			sx = (float)(std::max(x0, std::min(x0 + w - 1, wx)) - x0) * kScreenW / std::max(1, w);
			sy = (float)(std::max(y0, std::min(y0 + h - 1, wy)) - y0) * kScreenH / std::max(1, h);
		}
		gx = std::max(0, std::min(kScreenW - 1, (int)sx));
		gy = std::max(0, std::min(kScreenH - 1, (int)sy));
	}
}

static int sciKey(const SDL_KeyboardEvent &k) {
	switch (k.keysym.sym) {
	case SDLK_UP: return 0x4800;
	case SDLK_DOWN: return 0x5000;
	case SDLK_LEFT: return 0x4b00;
	case SDLK_RIGHT: return 0x4d00;
	case SDLK_HOME: return 0x4700;
	case SDLK_END: return 0x4f00;
	case SDLK_PAGEUP: return 0x4900;
	case SDLK_PAGEDOWN: return 0x5100;
	case SDLK_INSERT: return 0x5200;
	case SDLK_DELETE: return 0x5300;
	case SDLK_RETURN: case SDLK_KP_ENTER: return 13;
	case SDLK_ESCAPE: return 27;
	case SDLK_BACKSPACE: return 8;
	case SDLK_TAB: return (k.keysym.mod & KMOD_SHIFT) ? 0x0f00 : 9;
	default: break;
	}
	if (k.keysym.sym >= SDLK_F1 && k.keysym.sym <= SDLK_F10) return 0x3b00 + (k.keysym.sym - SDLK_F1) * 0x100;
	return 0;
}

// The open in-game chat box takes the keyboard and the mouse wheel; the mouse buttons and the pointer stay the game's.
bool SdlFrontend::chatBoxEvent(const SDL_Event &ev) {
	const size_t maxLen = 200;   // the server's limit
	auto add = [&](const char *s) { for (; *s; s++) if ((unsigned char)*s >= 32 && (unsigned char)*s < 127 && _chatBox.text.size() < maxLen) _chatBox.text += *s; };
	switch (ev.type) {
	case SDL_TEXTINPUT: add(ev.text.text); return true;
	case SDL_MOUSEWHEEL: _chatBox.scroll += ev.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -ev.wheel.y : ev.wheel.y; return true;
	case SDL_KEYUP: return true;
	case SDL_KEYDOWN: {
		SDL_Keycode k = ev.key.keysym.sym;
		if (k == SDLK_F11) return false;
		if (k == SDLK_ESCAPE) { closeChat(); return true; }
		if (k == SDLK_RETURN || k == SDLK_KP_ENTER) {
			std::string t = _chatBox.text;
			closeChat();
			while (!t.empty() && t.back() == ' ') t.pop_back();
			if (!t.empty() && _chatSend) { auto send = _chatSend; send(t); }
			return true;
		}
		if (k == SDLK_BACKSPACE) { if (!_chatBox.text.empty()) _chatBox.text.pop_back(); return true; }
		if (k == SDLK_PAGEUP) { _chatBox.scroll += 4; return true; }
		if (k == SDLK_PAGEDOWN) { _chatBox.scroll -= 4; if (_chatBox.scroll < 0) _chatBox.scroll = 0; return true; }
		if (k == SDLK_v && (ev.key.keysym.mod & KMOD_CTRL)) {
			if (char *clip = SDL_GetClipboardText()) { add(clip); SDL_free(clip); }
			return true;
		}
		return true;   // every other key belongs to the box while it is open (no game keys, no Tab skip)
	}
	default: return false;
	}
}

void SdlFrontend::pump() {
	log::beat();   // the window is being looked after: a still picture is not a hang (the watchdog needs this, not only new frames)
	SDL_Event ev;
	ctlPoll(); while (SDL_PollEvent(&ev)) {
		InputEvent e;
		if (_chatBox.open && chatBoxEvent(ev)) continue;
		// Online, the middle and right buttons: on your own turn they are the game's (ctrl-click: the goal meter,
		// shift-click: the statistics). While another player's turn plays the game takes no input: they open the same
		// screens for a look that is undone afterwards (setPeek); without that, the middle button opens F1's screens.
		// Online, F6 / F4: the goal meter / statistics, as the manual has them (= the middle / right button).
		if (_chatKeys && !_gameMenu && ev.type == SDL_KEYDOWN && (ev.key.keysym.sym == SDLK_F6 || ev.key.keysym.sym == SDLK_F4)) {
			const bool goals = ev.key.keysym.sym == SDLK_F6;
			if (_ignoreInput) {
				if (_peek) _peekWanted = goals ? 1 : 2;
				else if (_hotkey && goals) _hotkey(1);
			} else {
				InputEvent c;
				c.message = 0; c.modifiers = goals ? 4 : 3; c.x = _mx; c.y = _my;
				c.type = 1; _queue.push_back(c);
				c.type = 2; _queue.push_back(c);
			}
			continue;
		}
		if (_ignoreInput && _chatKeys && (ev.type == SDL_MOUSEBUTTONDOWN || ev.type == SDL_MOUSEBUTTONUP) &&
		    (ev.button.button == SDL_BUTTON_MIDDLE || ev.button.button == SDL_BUTTON_RIGHT)) {
			if (ev.type == SDL_MOUSEBUTTONDOWN) {
				toGame(ev.button.x, ev.button.y, _mx, _my);
				if (_peek) _peekWanted = ev.button.button == SDL_BUTTON_MIDDLE ? 1 : 2;
				else if (_hotkey && ev.button.button == SDL_BUTTON_MIDDLE) _hotkey(1);
			}
			continue;
		}
		if (_ignoreInput && (ev.type == SDL_MOUSEMOTION || ev.type == SDL_MOUSEBUTTONDOWN || ev.type == SDL_MOUSEBUTTONUP || ev.type == SDL_TEXTINPUT ||
		                     (ev.type == SDL_KEYDOWN && ev.key.keysym.sym != SDLK_F11 && ev.key.keysym.sym != SDLK_ESCAPE && !(_chatKeys && (ev.key.keysym.sym == SDLK_RETURN || ev.key.keysym.sym == SDLK_KP_ENTER || ev.key.keysym.sym == SDLK_F2 || ev.key.keysym.sym == SDLK_TAB))))) continue;   // the log drives the game
		switch (ev.type) {
		case SDL_QUIT: _quit = true; throw QuitRequested();
		case SDL_MOUSEMOTION:
			toGame(ev.motion.x, ev.motion.y, _mx, _my);
			if (getenv("JDEBUG")) fprintf(stderr, "motion win %d,%d -> game %d,%d\n", ev.motion.x, ev.motion.y, _mx, _my);
			if (_hb.armed && _hb.inside(_mx, _my) != _hb.held) { _hb.held = !_hb.held; if (_hb.changed) _hb.changed(); }   // dragged off / back on
			break;
		case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP:
			toGame(ev.button.x, ev.button.y, _mx, _my);
			if (ev.button.button == SDL_BUTTON_LEFT) {   // the host's button on a game screen: its clicks are not the game's
				if (ev.type == SDL_MOUSEBUTTONDOWN && !_hb.armed && _hb.visible && _hb.inside(_mx, _my) && _hb.visible()) {
					_hb.armed = _hb.held = true;
					if (_hb.changed) _hb.changed();
					break;
				}
				if (ev.type == SDL_MOUSEBUTTONUP && _hb.armed) {
					const bool over = _hb.inside(_mx, _my);
					_hb.armed = _hb.held = false;
					if (_hb.changed) _hb.changed();
					if (over && _hb.action) { auto a = _hb.action; a(); }
					break;
				}
			}
			e.type = ev.type == SDL_MOUSEBUTTONDOWN ? 1 : 2;
			e.message = 0;
			e.modifiers = ev.button.button == SDL_BUTTON_RIGHT ? 3 : ev.button.button == SDL_BUTTON_MIDDLE ? 4 : 0;   // right click = shift-click (statistics), middle click = ctrl-click (goals)
			e.x = _mx; e.y = _my;
			_queue.push_back(e);
			break;
		case SDL_KEYDOWN: {
			if (ev.key.keysym.sym == SDLK_F11) { toggleFullscreen(); break; }
			if (_chatKeys && _chatSend && (ev.key.keysym.sym == SDLK_RETURN || ev.key.keysym.sym == SDLK_KP_ENTER)) {   // online: Enter opens the chat box over the game
				closeChat(); _chatBox.open = true; SDL_StartTextInput(); break;
			}
			if (_hotkey && _chatKeys && (ev.key.keysym.sym == SDLK_RETURN || ev.key.keysym.sym == SDLK_KP_ENTER)) { _hotkey(2); break; }   // online: Enter = write a chat message
			if (_hotkey && _chatKeys && ev.key.keysym.sym == SDLK_TAB) { _hotkey(4); break; }   // Tab = skip the move being watched
			if (_hotkey && _chatKeys && ev.key.keysym.sym == SDLK_F2) { _hotkey(3); break; }                                              // F2 = chat log
			if (_hotkey && ev.key.keysym.sym == SDLK_F12) { _hotkey(6); break; }   // F12 always opens the settings
			if (_hotkey && !_escGame && ev.key.keysym.sym == SDLK_ESCAPE) { _hotkey(6); break; }   // Esc opens the settings menu (it closes the game's menu bar while that is open)
			if (!_gameMenu && _removalKey && (ev.key.keysym.mod & KMOD_CTRL) && ev.key.keysym.sym == SDLK_z && _removalKey()) {   // online, the removal turn only
				e.type = 4; e.message = 26; e.x = _mx; e.y = _my; _queue.push_back(e); break;
			}
			if (_gameMenu && (ev.key.keysym.mod & KMOD_CTRL) && ev.key.keysym.sym >= SDLK_a && ev.key.keysym.sym <= SDLK_z) {   // Ctrl-letter shortcuts of the game's menus
				e.type = 4; e.message = ev.key.keysym.sym - SDLK_a + 1; e.x = _mx; e.y = _my; _queue.push_back(e); break;
			}
			if (_hotkey && _captureF1 && ev.key.keysym.sym == SDLK_F1) { _hotkey(1); break; }   // online games: F1 = everyone's goals and stats
#ifdef JONES_TEST_BUILD
			if (ev.key.keysym.sym == SDLK_F10) break;   // F10 = the recorder (setF10), never the game's
#endif
			// F5-F9 are the game's own (save, goals, restore, messages, restart), as in the original; the port's settings
			// are under Esc / F12. Online, save, restore and restart would break the shared game: those stay off.
			if (_chatKeys && (ev.key.keysym.sym == SDLK_F5 || ev.key.keysym.sym == SDLK_F7 || ev.key.keysym.sym == SDLK_F9)) break;
			int k = sciKey(ev.key);
			if (k) { e.type = 4; e.message = k; e.x = _mx; e.y = _my; _queue.push_back(e); }
			break;
		}
		case SDL_MOUSEWHEEL: {   // a scrolling list (the Statistics screen): the wheel is its Up/Down arrows
			if (_ignoreInput || !_wheelScrolls || !_wheelScrolls()) break;
			int y = ev.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -ev.wheel.y : ev.wheel.y;
			for (int i = 0; i < std::min(std::abs(y), 3); i++) { e.type = 4; e.message = y > 0 ? 0x4800 : 0x5000; e.x = _mx; e.y = _my; _queue.push_back(e); }
			break;
		}
		case SDL_TEXTINPUT:
			for (const char *c = ev.text.text; *c; c++)
				if ((unsigned char)*c >= 32 && (unsigned char)*c < 127) { e.type = 4; e.message = *c; e.x = _mx; e.y = _my; _queue.push_back(e); }
			break;
		case SDL_CONTROLLERDEVICEADDED: case SDL_CONTROLLERDEVICEREMOVED: case SDL_CONTROLLERAXISMOTION:
		case SDL_CONTROLLERBUTTONDOWN: case SDL_CONTROLLERBUTTONUP:
			padEvent(ev);
			break;
		default: break;
		}
	}
}

// A gamepad as Sierra's joystick.drv: the stick (or D-pad) reads as a 3x3 grid, a direction event (type 0x40,
// message 1 up ... 8 up-left clockwise, 0 centred) whenever the cell changes; button 1 (A) and button 2 (B) give
// joystick down/up events (0x100/0x200), button 2 with modifiers 3. The game's Event class turns a press into Enter
// (button 1) or Esc (button 2). Start opens the settings.
void SdlFrontend::padEvent(const SDL_Event &ev) {
	auto reset = [&]() { _joyB1 = _joyB2 = false; _joyDir = _axX = _axY = _dpad = 0; };
	if (ev.type == SDL_CONTROLLERDEVICEADDED) {
		if (!_pad && (_pad = SDL_GameControllerOpen(ev.cdevice.which))) { reset(); LOGI("gamepad: %s", SDL_GameControllerName(_pad)); }
		return;
	}
	const SDL_JoystickID mine = _pad ? SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(_pad)) : -1;
	if (ev.type == SDL_CONTROLLERDEVICEREMOVED) {
		if (_pad && ev.cdevice.which == mine) { SDL_GameControllerClose(_pad); _pad = nullptr; reset(); LOGI("gamepad removed"); }
		return;
	}
	if (!_pad || ev.cbutton.which != mine) return;
	InputEvent e;
	e.x = _mx; e.y = _my;
	if (ev.type == SDL_CONTROLLERBUTTONDOWN || ev.type == SDL_CONTROLLERBUTTONUP) {
		const bool down = ev.type == SDL_CONTROLLERBUTTONDOWN;
		const int b = ev.cbutton.button;
		if (b == SDL_CONTROLLER_BUTTON_START) { if (down && _hotkey) _hotkey(6); return; }
		if (_ignoreInput || !_joyOn) return;
		if (b == SDL_CONTROLLER_BUTTON_A || b == SDL_CONTROLLER_BUTTON_B) {
			bool &held = b == SDL_CONTROLLER_BUTTON_A ? _joyB1 : _joyB2;
			if (held == down) return;
			held = down;
			e.type = down ? 0x100 : 0x200;
			e.modifiers = b == SDL_CONTROLLER_BUTTON_A ? 0 : 3;
			_queue.push_back(e);
			return;
		}
		int bit = b == SDL_CONTROLLER_BUTTON_DPAD_UP ? 1 : b == SDL_CONTROLLER_BUTTON_DPAD_DOWN ? 2 : b == SDL_CONTROLLER_BUTTON_DPAD_LEFT ? 4 : b == SDL_CONTROLLER_BUTTON_DPAD_RIGHT ? 8 : 0;
		if (!bit) return;
		_dpad = down ? _dpad | bit : _dpad & ~bit;
	} else if (ev.type == SDL_CONTROLLERAXISMOTION) {
		if (ev.caxis.axis == SDL_CONTROLLER_AXIS_LEFTX) _axX = ev.caxis.value;
		else if (ev.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY) _axY = ev.caxis.value;
		else return;
		if (_ignoreInput || !_joyOn) return;
	} else return;
	// The driver's centre cell is half to one and a half times the centred reading: half the stick's travel.
	const int half = 16384;
	int col = _axX < -half ? 0 : _axX > half ? 2 : 1, row = _axY < -half ? 0 : _axY > half ? 2 : 1;
	if (_dpad) { col = (_dpad & 4) ? 0 : (_dpad & 8) ? 2 : 1; row = (_dpad & 1) ? 0 : (_dpad & 2) ? 2 : 1; }
	static const int dirs[9] = {8, 1, 2, 7, 0, 3, 6, 5, 4};   // joystick.drv's table at 0x6f
	const int dir = dirs[row * 3 + col];
	if (dir == _joyDir) return;
	_joyDir = dir;
	e.type = 0x40;
	e.message = dir;
	_queue.push_back(e);
}

void SdlFrontend::setInputSource(std::function<bool(long, InputEvent &, int &, int &)> s) {
	_source = std::move(s);
	_ignoreInput = (bool)_source;
	_queue.clear();
}

void SdlFrontend::beginPeek(PeekSave &s) {
	s.polls = _polls; s.lastTicks = _lastTicks; s.start = _start; s.turbo = _turbo; s.ignoreInput = _ignoreInput; s.mx = _mx; s.my = _my;
	s.queue = std::move(_queue); _queue.clear();
	_peeking = true;
	_turbo = false;
	_ignoreInput = false;
	_start = (int64_t)SDL_GetTicks64() - (int64_t)_lastTicks * 1000 / 60;   // the look runs at normal speed from here
}

void SdlFrontend::endPeek(const PeekSave &s) {
	_polls = s.polls; _lastTicks = s.lastTicks; _turbo = s.turbo; _ignoreInput = s.ignoreInput; _mx = s.mx; _my = s.my;
	_queue = s.queue;
	_hb.armed = _hb.held = false;
	_peeking = false;
	_peekWanted = 0;
	_start = (int64_t)SDL_GetTicks64() - (int64_t)_lastTicks * 1000 / 60;   // pace on from now, not from before the look (no burst)
}

void SdlFrontend::servicePeek() {
	const int k = _peekWanted;
	_peekWanted = 0;
	if (!k || _peeking || !_peek || !_ignoreInput) return;
	auto p = _peek;
	p(k);
}

void SdlFrontend::setTurbo(bool on) {
	if (_turbo && !on) _start = (int64_t)SDL_GetTicks64() - (int64_t)_lastTicks * 1000 / 60;   // pacing resumes from where the game clock is now
	_turbo = on;
}

bool SdlFrontend::pollEvent(InputEvent &out) {
	pump();
	if (_peekWanted && !_peeking) servicePeek();
	_polls++;
	if (_peeking) {   // a look during another player's turn: live input, nothing recorded or checked
		const bool have = !_queue.empty();
		if (have) { out = _queue.front(); _queue.erase(_queue.begin()); }
		return have;
	}
	if (_pollHook) _pollHook(_polls);
	if (_source) {
		out = InputEvent();
		bool have = _source(_polls, out, _mx, _my);
		if (_tap) _tap(_polls, have ? &out : nullptr, _mx, _my);
		if (_recTap) _recTap(_polls, have ? &out : nullptr, _mx, _my);
		return have;
	}
	const bool have = !_queue.empty();
	if (have) { out = _queue.front(); _queue.erase(_queue.begin()); }
	if (_tap) _tap(_polls, have ? &out : nullptr, _mx, _my);
	if (_recTap) _recTap(_polls, have ? &out : nullptr, _mx, _my);
	return have;
}

void SdlFrontend::show() {
	log::beat();   // a host screen (menu, notice) is up and drawing
	if (_hostOn && SDL_GetRenderTarget(_ren) == _hostTex) { presentHost(); return; }
	presentWindow();
}

void SdlFrontend::presentWindow() {
	syncWindowSize();
	if (_frameTap && SDL_GetTicks64() - _lastGrab >= (uint64_t)_frameEvery) {
		_lastGrab = SDL_GetTicks64();
		int w = 0, h = 0;
		SDL_GetRendererOutputSize(_ren, &w, &h);
		if (w > 0 && h > 0) {
			_grab.resize((size_t)w * h);
			if (SDL_RenderReadPixels(_ren, nullptr, SDL_PIXELFORMAT_ARGB8888, _grab.data(), w * 4) == 0) _frameTap(_grab.data(), w, h);
		}
	}
	if (_rec && (SDL_GetTicks64() / 500) % 2 == 0) {   // test-build recorder running: blinking red square, top left
		int w = 0, h = 0;
		SDL_GetRendererOutputSize(_ren, &w, &h);
		const int sz = std::max(10, h / 40);
		SDL_Rect logical; SDL_RenderGetViewport(_ren, &logical);
		float sx = 1, sy = 1; SDL_RenderGetScale(_ren, &sx, &sy);
		int lw = 0, lh = 0; SDL_RenderGetLogicalSize(_ren, &lw, &lh);
		SDL_RenderSetLogicalSize(_ren, 0, 0); SDL_RenderSetScale(_ren, 1, 1); SDL_RenderSetViewport(_ren, nullptr);
		SDL_Rect r{sz / 2, sz / 2, sz, sz};
		SDL_SetRenderDrawColor(_ren, 0, 0, 0, 255); SDL_RenderFillRect(_ren, &r);
		r = {sz / 2 + 2, sz / 2 + 2, sz - 4, sz - 4};
		SDL_SetRenderDrawColor(_ren, 255, 0, 0, 255); SDL_RenderFillRect(_ren, &r);
		if (lw && lh) SDL_RenderSetLogicalSize(_ren, lw, lh);
		else { SDL_RenderSetScale(_ren, sx, sy); SDL_RenderSetViewport(_ren, &logical); }
	}
	log::step("showing a frame (SDL_RenderPresent, waits for the display)");
	SDL_RenderPresent(_ren);
	log::step(nullptr);
}

static int f10Watch(void *self, SDL_Event *e) {
	if (e->type == SDL_KEYDOWN && e->key.keysym.sym == SDLK_F10 && !e->key.repeat) {
		auto *fe = (SdlFrontend *)self;
		fe->f10Pressed();
	}
	return 0;
}

void SdlFrontend::setF10(std::function<void()> f) {
	_f10 = std::move(f);
	if (!_f10Watch) { _f10Watch = true; SDL_AddEventWatch(f10Watch, this); }
}

void SdlFrontend::injectClick(int x, int y) {
	warpMouse(x, y);
	InputEvent e;
	e.type = 1; e.x = x; e.y = y;
	_queue.push_back(e);
	e.type = 2;
	_queue.push_back(e);
}

void SdlFrontend::setTitle(const std::string &t) { if (_win) SDL_SetWindowTitle(_win, t.c_str()); }

void SdlFrontend::warpMouse(int x, int y) {
	_mx = x; _my = y;
	if (_source) return;   // replaying: the pointer follows the log, not the real mouse
	int wx, wy;
	{
		int dw = 0, dh = 0, x0, y0, w, h;
		SDL_GetRendererOutputSize(_ren, &dw, &dh);
		crt_fit_rect(dw, dh, kScreenW, kScreenH, &x0, &y0, &w, &h);
		wx = x0 + (int)((x + 0.5f) * w / kScreenW);
		wy = y0 + (int)((y + 0.5f) * h / kScreenH);
	}
	SDL_WarpMouseInWindow(_win, wx, wy);
}

void SdlFrontend::waitUntil(int ticks) {
	const int prev = _lastTicks;
	_lastTicks = ticks;
	if (_turbo) {
		pump();
		if (_tickHook && !_peeking) _tickHook(ticks);
		return;
	}
	// The game clock went back (a new game starts at 0) or jumped far ahead (a restored save): pace from here on.
	// Only small steps are real waits; without this, the first wait after a reset could last as long as the old game ran.
	if (ticks < prev || ticks - prev > 600) _start = (int64_t)SDL_GetTicks64() - (int64_t)ticks * 1000 / 60;
	const int64_t target = _start + (int64_t)ticks * 1000 / 60;
	// Sleep in display-frame steps (60 per second) instead of one long delay, moving the pointer and keeping the
	// window responsive in between, so the picture is refreshed at the display rate whatever the game's own speed.
	const int64_t entered = (int64_t)SDL_GetTicks64();
	if (target > entered + 2000 && getenv("JREPLAYLOG")) LOGI("waitUntil: ticks %d is %lld ms ahead (start %lld, now %lld, polls %ld)", ticks, (long long)(target - entered), (long long)_start, (long long)entered, _polls);
	for (;;) {
		const int64_t now = (int64_t)SDL_GetTicks64();
		// A host screen opened from pump() (settings, chat) rebases _start when it closes; take the deadline from the
		// new base, or the time spent there would be counted as falling behind and added to _start a second time
		// (the game then waited as long as the menu had been open).
		const int64_t target = _start + (int64_t)ticks * 1000 / 60;
		if (now >= target) {
			if (now - target > 250) _start += now - target;   // fell behind (loading, dragging the window): resync
			break;
		}
		const int64_t step = std::min<int64_t>(target - now, 16);
		SDL_Delay((Uint32)step);
		pump();
		if (_tickHook && !_peeking) { int64_t t = ((int64_t)SDL_GetTicks64() - _start) * 60 / 1000; if (t > ticks) t = ticks; if (t > 0) _tickHook((int)t); }   // keep the music moving in real time during long waits
		if (refreshPointer) refreshPointer(target > entered ? std::min(1.0f, (float)((int64_t)SDL_GetTicks64() - entered) / (float)(target - entered)) : 1.0f);
	}
	if (_tickHook && !_peeking) _tickHook(ticks);   // the game only ever observes sound state at exactly its own clock
}

int SdlFrontend::form(const std::string &title, std::vector<FormField> &fields, const std::vector<std::string> &buttons, const std::string &message, int startFocus) {
	const int W = 640, H = 480;
	int prevW = 0, prevH = 0;
	currentLogical(prevW, prevH);
	hostLogical(W, H);
	SystemCursor cursorShown;
	SDL_StartTextInput();
	const int nf = (int)fields.size(), nb = (int)buttons.size(), n = nf + nb;
	int focus = std::max(0, std::min(startFocus, n - 1)), result = -2;
	const int PW = 500, inner = PW - 48, fieldH = 62, bh = 38;
	const int msgH = message.empty() ? 0 : 30;
	const int PH = kTitleH + 16 + msgH + nf * fieldH + 14 + bh + 18 + 26;
	SDL_Rect panel{(W - PW) / 2, std::max(8, 200 - PH / 2), PW, PH};
	auto boxRect = [&](int i) { return SDL_Rect{panel.x + 24, panel.y + kTitleH + 16 + msgH + i * fieldH + 22, inner, 28}; };
	auto btnRect = [&](int i) {
		int rowW = 0;
		for (const auto &b : buttons) rowW += textW(b, 2) + 36;
		rowW += 14 * (nb - 1);
		int x = panel.x + 24 + (inner - rowW) / 2;
		for (int k = 0; k < i; k++) x += textW(buttons[k], 2) + 36 + 14;
		return SDL_Rect{x, panel.y + kTitleH + 16 + msgH + nf * fieldH + 14, textW(buttons[i], 2) + 36, bh};
	};
	auto inside = [](SDL_Rect r, int x, int y) { return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h; };
	auto press = [&]() { if (focus < nf) { if (focus == nf - 1) result = 0; else focus++; } else result = focus - nf; };
	while (result == -2) {
		SDL_Event ev;
		ctlPoll(); while (SDL_PollEvent(&ev)) {
			if (ev.type == SDL_QUIT) { SDL_StopTextInput(); _quit = true; applyLogicalSize(); throw QuitRequested(); }
			if (ev.type == SDL_TEXTINPUT && focus < nf) {
				FormField &f = fields[focus];
				for (const char *c = ev.text.text; *c; c++) if ((unsigned char)*c >= 32 && (unsigned char)*c < 127 && f.value.size() < f.maxLen) f.value += *c;
			}
			if (ev.type == SDL_MOUSEMOTION) for (int i = 0; i < nb; i++) if (inside(btnRect(i), ev.motion.x, ev.motion.y)) focus = nf + i;
			if (ev.type == SDL_MOUSEBUTTONDOWN && ev.button.button == SDL_BUTTON_LEFT) {
				for (int i = 0; i < nf; i++) { SDL_Rect r = boxRect(i); r.y -= 22; r.h += 22; if (inside(r, ev.button.x, ev.button.y)) focus = i; }
				for (int i = 0; i < nb; i++) if (inside(btnRect(i), ev.button.x, ev.button.y)) result = i;
			}
			if (ev.type == SDL_KEYDOWN) {
				SDL_Keycode k = ev.key.keysym.sym;
				bool shift = (ev.key.keysym.mod & KMOD_SHIFT) != 0;
				if (k == SDLK_F11) { toggleFullscreen(); hostLogical(W, H); }
				else if (k == SDLK_ESCAPE) result = -1;
				else if ((k == SDLK_TAB && !shift) || k == SDLK_DOWN) focus = (focus + 1) % n;
				else if ((k == SDLK_TAB && shift) || k == SDLK_UP) focus = (focus + n - 1) % n;
				else if (focus >= nf && (k == SDLK_RIGHT || k == SDLK_LEFT)) focus = nf + (focus - nf + (k == SDLK_RIGHT ? 1 : nb - 1)) % nb;
				else if (k == SDLK_RETURN || k == SDLK_KP_ENTER) press();
				else if (focus >= nf && k == SDLK_SPACE) press();
				else if (focus < nf && k == SDLK_BACKSPACE && !fields[focus].value.empty()) fields[focus].value.pop_back();
				else if (focus < nf && k == SDLK_v && (ev.key.keysym.mod & KMOD_CTRL)) {
					if (char *clip = SDL_GetClipboardText()) {
						FormField &f = fields[focus];
						for (const char *c = clip; *c; c++) if ((unsigned char)*c >= 32 && (unsigned char)*c < 127 && f.value.size() < f.maxLen) f.value += *c;
						SDL_free(clip);
					}
				}
			}
		}
		drawBackdrop();
		SDL_SetRenderDrawBlendMode(_ren, SDL_BLENDMODE_BLEND);
		panelBox(_ren, panel);
		titleBar(_ren, panel, title);
		if (!message.empty()) {
			std::string m = message.size() > (size_t)(inner / 12) ? message.substr(0, inner / 12) : message;
			boldText(_ren, panel.x + 24, panel.y + kTitleH + 16, m, 2, kRed);
		}
		for (int i = 0; i < nf; i++) {
			SDL_Rect box = boxRect(i);
			boldText(_ren, box.x, box.y - 20, fields[i].label, 2, kInk);
			fill(_ren, box, SDL_Color{255, 255, 255, 255});
			frame(_ren, box, focus == i ? kTeal : kInk, focus == i ? 3 : 2);
			size_t room = (size_t)((box.w - 16) / 12) - 1;
			std::string shown = fields[i].secret ? std::string(fields[i].value.size(), '*') : fields[i].value;
			if (shown.size() > room) shown = shown.substr(shown.size() - room);
			if (focus == i && (SDL_GetTicks64() / 500) % 2 == 0) shown += "_";
			boldText(_ren, box.x + 8, box.y + 7, shown, 2, kInk);
		}
		for (int i = 0; i < nb; i++) {
			SDL_Rect b = btnRect(i);
			SDL_Color tc = tealButton(_ren, b, focus == nf + i || (focus < nf && i == 0));
			if (focus == nf + i) { SDL_Rect o{b.x - 3, b.y - 3, b.w + 6, b.h + 6}; frame(_ren, o, kInk, 2); }
			centerText(_ren, b.x + b.w / 2, b.y + (bh - 14) / 2, buttons[i], 2, tc);
		}
		centerText(_ren, panel.x + panel.w / 2, panel.y + panel.h - 28, "TAB NEXT BOX  ENTER OK  ESC CANCEL", 2, kGrey);
		show();
		SDL_Delay(16);
	}
	SDL_StopTextInput();
	restoreLogical(prevW, prevH);
	return result;
}

} // namespace jones
