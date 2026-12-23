// Test control channel for the real client (JONES_CTL=<fifo>): drive a running game, its menus and its online play
// from scripts (tools/jctl.sh). Commands are read at every event loop, so they work in the game, in host menus and in
// prompts alike. Mouse commands take game coordinates (320x200) and go into the input queue exactly as live mouse
// input does (so an online turn logs them); keys and text are pushed as SDL events; "pad" drives a virtual gamepad.
//
//   click X Y [r|m]   press and release (r = right button, m = middle)    down X Y / up X Y / move X Y
//   key NAME          SDL key name, optionally ctrl+ / shift+ (Return, Escape, Up, F2, Tab, ctrl+s, a ...)
//   text STRING       typed text (prompts: names, chat)
//   wheel N           mouse wheel N notches (positive = away from you, as scrolling up)
//   pad BUTTON        press and release a gamepad button (a b x y start back dpup dpdown dpleft dpright)
//   pad hold BUTTON / pad release BUTTON / pad axis leftx|lefty VALUE (-32768..32767)
//   menu              the open host menu: title and rows ("> " = selected, [n] = can be chosen)
//   pick TEXT|N       choose the menu row whose label contains TEXT (or row N)
//   status            polls, menu title and the host's status line (online state, dialog, week ...)
//   shot FILE.png     the window as it was last presented
//   quit              close the program as the window's close button does
#include "sdl_frontend.h"
extern "C" {
#include "crt/crt_filter.h"
}
#include "log.h"
#include "../tools/pngwrite.h"
#include <SDL.h>
#include <sstream>
#include <vector>
#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif

namespace jones {

void SdlFrontend::ctlOpen(const std::string &path) {
#ifndef _WIN32
	_ctlFd = open(path.c_str(), O_RDONLY | O_NONBLOCK);
	_ctlOut = path + ".out";
	if (_ctlFd < 0) { LOGW("control channel: cannot open %s", path.c_str()); return; }
	LOGI("control channel: %s", path.c_str());
	if (FILE *f = fopen(_ctlOut.c_str(), "a")) { fprintf(f, "ready\n"); fclose(f); }
#else
	(void)path;
#endif
}

void SdlFrontend::ctlPoll() {
#ifndef _WIN32
	if (_ctlFd < 0) return;
	char b[4096];
	for (;;) {
		ssize_t n = read(_ctlFd, b, sizeof b);
		if (n <= 0) break;
		_ctlBuf.append(b, (size_t)n);
	}
	size_t nl;
	while ((nl = _ctlBuf.find('\n')) != std::string::npos) {
		std::string line = _ctlBuf.substr(0, nl);
		_ctlBuf.erase(0, nl + 1);
		if (!line.empty() && line.back() == '\r') line.pop_back();
		if (line.empty()) continue;
		std::string out = ctlRun(line);
		if (!out.empty() && out.back() != '\n') out += '\n';
		if (FILE *f = fopen(_ctlOut.c_str(), "a")) { fprintf(f, "%sdone %ld\n", out.c_str(), ++_ctlCount); fclose(f); }
	}
#endif
}

static int ctlPadButton(const std::string &n) {
	static const struct { const char *name; int b; } k[] = {
		{"a", SDL_CONTROLLER_BUTTON_A}, {"b", SDL_CONTROLLER_BUTTON_B}, {"x", SDL_CONTROLLER_BUTTON_X}, {"y", SDL_CONTROLLER_BUTTON_Y},
		{"back", SDL_CONTROLLER_BUTTON_BACK}, {"start", SDL_CONTROLLER_BUTTON_START},
		{"dpup", SDL_CONTROLLER_BUTTON_DPAD_UP}, {"dpdown", SDL_CONTROLLER_BUTTON_DPAD_DOWN},
		{"dpleft", SDL_CONTROLLER_BUTTON_DPAD_LEFT}, {"dpright", SDL_CONTROLLER_BUTTON_DPAD_RIGHT}};
	for (auto &e : k) if (n == e.name) return e.b;
	return -1;
}

std::string SdlFrontend::ctlRun(const std::string &line) {
	std::istringstream in(line);
	std::string cmd;
	in >> cmd;
	std::ostringstream o;
	const bool replaying = _source != nullptr || _ignoreInput;
	auto mouse = [&](int type, int x, int y, int mods) {
		x = std::max(0, std::min(kScreenW - 1, x)); y = std::max(0, std::min(kScreenH - 1, y));
		warpMouse(x, y);
		if (type == 0) return;
		InputEvent e;
		e.type = type; e.message = 0; e.modifiers = mods; e.x = x; e.y = y;
		_queue.push_back(e);
	};
	if (cmd == "click" || cmd == "down" || cmd == "up" || cmd == "move") {
		int x = -1, y = -1; std::string b;
		in >> x >> y >> b;
		if (x < 0 || y < 0) return "error: " + cmd + " X Y";
		if (replaying) return "ignored: a replay drives the game";
		int mods = b == "r" ? 3 : b == "m" ? 4 : 0;
		if (cmd == "move") mouse(0, x, y, 0);
		else if (cmd == "down") mouse(1, x, y, mods);
		else if (cmd == "up") mouse(2, x, y, mods);
		else { mouse(1, x, y, mods); mouse(2, x, y, mods); }
		o << cmd << " " << x << "," << y;
	} else if (cmd == "sdl") {   // real mouse events through the window (host buttons, the look during another player's turn)
		std::string what, b; int x = -1, y = -1;
		in >> what >> x >> y >> b;
		if (x < 0 || y < 0 || (what != "down" && what != "up" && what != "click" && what != "move")) return "error: sdl down|up|click|move X Y [l|m|r]";
		int dw = 0, dh = 0, x0, y0, w, h;
		SDL_GetRendererOutputSize(_ren, &dw, &dh);
		crt_fit_rect(dw, dh, kScreenW, kScreenH, &x0, &y0, &w, &h);
		const int wx = x0 + (int)((x + 0.5f) * w / kScreenW), wy = y0 + (int)((y + 0.5f) * h / kScreenH);
		const Uint8 btn = b == "r" ? SDL_BUTTON_RIGHT : b == "m" ? SDL_BUTTON_MIDDLE : SDL_BUTTON_LEFT;
		const Uint32 wid = _win ? SDL_GetWindowID(_win) : 0;
		SDL_Event ev{};
		ev.type = SDL_MOUSEMOTION; ev.motion.windowID = wid; ev.motion.x = wx; ev.motion.y = wy;
		SDL_PushEvent(&ev);
		auto button = [&](bool down) {
			SDL_Event e{};
			e.type = down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
			e.button.windowID = wid; e.button.button = btn; e.button.state = down ? SDL_PRESSED : SDL_RELEASED; e.button.clicks = 1;
			e.button.x = wx; e.button.y = wy;
			SDL_PushEvent(&e);
		};
		if (what == "down" || what == "click") button(true);
		if (what == "up" || what == "click") button(false);
		o << "sdl " << what << " " << x << "," << y;
	} else if (cmd == "key") {
		std::string name;
		std::getline(in >> std::ws, name);
		Uint16 mod = 0;
		for (;;) {
			if (name.rfind("ctrl+", 0) == 0) { mod |= KMOD_LCTRL; name = name.substr(5); }
			else if (name.rfind("shift+", 0) == 0) { mod |= KMOD_LSHIFT; name = name.substr(6); }
			else break;
		}
		SDL_Keycode k = SDL_GetKeyFromName(name.c_str());
		if (k == SDLK_UNKNOWN) return "error: unknown key " + name;
		SDL_Event ev{};
		ev.type = SDL_KEYDOWN;
		ev.key.state = SDL_PRESSED;
		ev.key.keysym.sym = k;
		ev.key.keysym.scancode = SDL_GetScancodeFromKey(k);
		ev.key.keysym.mod = mod;
		ev.key.windowID = _win ? SDL_GetWindowID(_win) : 0;
		SDL_PushEvent(&ev);
		ev.type = SDL_KEYUP; ev.key.state = SDL_RELEASED;
		SDL_PushEvent(&ev);
		o << "key " << SDL_GetKeyName(k);
	} else if (cmd == "text") {
		std::string t;
		std::getline(in >> std::ws, t);
		for (size_t i = 0; i < t.size();) {   // one event per character, as typing gives
			SDL_Event ev{};
			ev.type = SDL_TEXTINPUT;
			ev.text.windowID = _win ? SDL_GetWindowID(_win) : 0;
			size_t n = 1;
			while (i + n < t.size() && ((unsigned char)t[i + n] & 0xc0) == 0x80) n++;
			memcpy(ev.text.text, t.data() + i, n);
			SDL_PushEvent(&ev);
			i += n;
		}
		o << "text " << t.size() << " bytes";
	} else if (cmd == "wheel") {
		int n = 0;
		in >> n;
		SDL_Event ev{};
		ev.type = SDL_MOUSEWHEEL;
		ev.wheel.windowID = _win ? SDL_GetWindowID(_win) : 0;
		ev.wheel.y = n;
		ev.wheel.direction = SDL_MOUSEWHEEL_NORMAL;
		SDL_PushEvent(&ev);
		o << "wheel " << n;
	} else if (cmd == "pad") {
#if SDL_VERSION_ATLEAST(2, 24, 0)
		if (!_ctlJoy) {
			SDL_VirtualJoystickDesc d;
			SDL_zero(d);
			d.version = SDL_VIRTUAL_JOYSTICK_DESC_VERSION;
			d.type = SDL_JOYSTICK_TYPE_GAMECONTROLLER;
			d.naxes = SDL_CONTROLLER_AXIS_MAX;
			d.nbuttons = SDL_CONTROLLER_BUTTON_MAX;
			d.name = "jctl virtual pad";
			int idx = SDL_JoystickAttachVirtualEx(&d);
			if (idx < 0 || !(_ctlJoy = SDL_JoystickOpen(idx))) return std::string("error: no virtual gamepad: ") + SDL_GetError();
			SDL_PumpEvents();   // the client takes the new controller now, so the first press already counts
			SDL_Event added;
			while (SDL_PeepEvents(&added, 1, SDL_GETEVENT, SDL_CONTROLLERDEVICEADDED, SDL_CONTROLLERDEVICEADDED) > 0) padEvent(added);
		}
		std::string what, arg;
		in >> what >> arg;
		if (what == "axis") {
			int v = 0; in >> v;
			int ax = arg == "leftx" ? SDL_CONTROLLER_AXIS_LEFTX : arg == "lefty" ? SDL_CONTROLLER_AXIS_LEFTY : -1;
			if (ax < 0) return "error: pad axis leftx|lefty VALUE";
			SDL_JoystickSetVirtualAxis(_ctlJoy, ax, (Sint16)std::max(-32768, std::min(32767, v)));
			o << "pad axis " << arg << " " << v;
		} else {
			std::string bn = (what == "hold" || what == "release") ? arg : what;
			int b = ctlPadButton(bn);
			if (b < 0) return "error: unknown pad button " + bn;
			if (what != "release") SDL_JoystickSetVirtualButton(_ctlJoy, b, SDL_PRESSED);
			if (what != "hold") {
				if (what != "release") { SDL_PumpEvents(); SDL_JoystickUpdate(); }   // the press is seen before the release
				SDL_JoystickSetVirtualButton(_ctlJoy, b, SDL_RELEASED);
			}
			o << "pad " << what << (bn == what ? "" : " " + bn);
		}
#else
		return "error: this SDL has no virtual gamepads";
#endif
	} else if (cmd == "menu") {
		o << (_ctlMenu.empty() ? "no menu" : _ctlMenu);
	} else if (cmd == "pick") {
		std::string t;
		std::getline(in >> std::ws, t);
		if (_ctlMenu.empty()) return "error: no menu open";
		_ctlPick = t;
		o << "pick " << t;
	} else if (cmd == "status") {
		std::string m = _ctlMenu.empty() ? "-" : _ctlMenu.substr(5, _ctlMenu.find('\n') - 5);
		o << "polls=" << _polls << " menu=" << m << (replaying ? " replaying=1" : " replaying=0");
		if (_ctlStatus) o << " " << _ctlStatus();
	} else if (cmd == "shot") {
		std::string path;
		std::getline(in >> std::ws, path);
		int w = 0, h = 0;
		// the window as shown (a host screen with CRT on draws into its own picture first)
		SDL_Texture *tgt = _ren ? SDL_GetRenderTarget(_ren) : nullptr;
		int lw = 0, lh = 0;
		if (tgt) { SDL_RenderGetLogicalSize(_ren, &lw, &lh); SDL_SetRenderTarget(_ren, nullptr); SDL_RenderSetLogicalSize(_ren, 0, 0); }
		struct Back { SDL_Renderer *r; SDL_Texture *t; int w, h; ~Back() { if (t) { SDL_RenderSetLogicalSize(r, w, h); SDL_SetRenderTarget(r, t); } } } back{_ren, tgt, lw, lh};
		if (!_ren || SDL_GetRendererOutputSize(_ren, &w, &h) != 0 || w <= 0) return "error: no picture";
		std::vector<uint8_t> px((size_t)w * h * 4);
		if (SDL_RenderReadPixels(_ren, nullptr, SDL_PIXELFORMAT_ABGR8888, px.data(), w * 4) != 0) return std::string("error: ") + SDL_GetError();
		for (size_t i = 3; i < px.size(); i += 4) px[i] = 255;
		if (!writePng(path, w, h, px)) return "error: cannot write " + path;
		o << "shot " << path << " " << w << "x" << h;
	} else if (cmd == "quit") {
		SDL_Event ev{};
		ev.type = SDL_QUIT;
		SDL_PushEvent(&ev);
		o << "quitting";
	} else return "error: unknown command " + cmd;
	return o.str();
}

} // namespace jones
