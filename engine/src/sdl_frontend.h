// SDL2 host: window, 8-bit to RGB presentation, keyboard/mouse events, pacing to the 60 Hz game clock.
#pragma once
#include "graphics.h"
#include <functional>
#include <string>
#include <vector>

struct SDL_Window;
struct SDL_Renderer;
struct SDL_Texture;
struct _SDL_GameController;
struct _SDL_Joystick;
union SDL_Event;

namespace jones {

struct QuitRequested {};
// Thrown out of the VM to rebuild the game with new asset settings. `file`: the game was saved just before (restored
// after the rebuild when the scripts are the same set: `logic` is the logic setting the save was made with).
struct RestartRequested { std::string file; int logic = -1; };

struct MenuRow {
	std::string label, value;
	bool selectable = true;
	int avatar = -1;   // game style only: a non-selectable row with an avatar (0-3) is shown as a player card (label = name, value = status), not as a list row
	int meter = -1;    // game style only: 0-100 draws a solid bar (drag it, or arrows / A / D; the action gets the change in percent as `delta`)
};

// A picture for the game-style screens: 0xAARRGGBB pixels (alpha 0 = transparent).
struct SkinImage {
	int w = 0, h = 0;
	std::vector<uint32_t> argb;
};

class SdlFrontend : public Frontend {
public:
	SdlFrontend();
	~SdlFrontend() override;
	bool init(int scale);
	void present(const uint8_t *screen, const Palette &pal) override;
	bool pollEvent(InputEvent &e) override;
	// Test builds: called on every poll with the poll number, the event handed to the game (or null) and the pointer.
	void setInputTap(std::function<void(long poll, const InputEvent *e, int mx, int my)> t) { _tap = std::move(t); }
	// Test-build recorder: its own copy of the same tap (online turn play uses the one above), and a frame tap that sees
	// every picture the window shows (game, menus, host screens) as ARGB pixels, just before it is shown.
	void setRecordTap(std::function<void(long poll, const InputEvent *e, int mx, int my)> t) { _recTap = std::move(t); }
	void setFrameTap(std::function<void(const uint32_t *px, int w, int h)> t, int everyMs = 100) { _frameTap = std::move(t); _frameEvery = everyMs; _lastGrab = 0; }
	long polls() const { return _polls; }
	void resetPolls() { _polls = 0; }
	// Called while the game waits, with the game-clock tick reached so far (about every 16 ms, and once at the target).
	void setTickHook(std::function<void(int tick)> h) { _tickHook = std::move(h); }
	void setRecIndicator(int state) { _rec = state; }   // test builds: 0 off, 2 recording (blinking red square, drawn on every screen, not recorded)
	// Test builds: F10 on any screen (game, menus, host screens), caught as SDL receives it.
	void setF10(std::function<void()> f);
	void f10Pressed() { if (_f10) { auto f = _f10; f(); } }
	// Online play. The poll hook runs at the start of every poll (before the event is chosen) and may block or throw.
	// With an input source set, the game is fed from it instead of the keyboard and mouse: it returns true when it
	// hands the game an event, and always sets the pointer position. Turbo runs without pacing or most drawing.
	void setPollHook(std::function<void(long poll)> h) { _pollHook = std::move(h); }
	void setInputSource(std::function<bool(long poll, InputEvent &e, int &mx, int &my)> s);
	bool hasInputSource() const { return (bool)_source; }
	void setTurbo(bool on);
	void flushInput() { _queue.clear(); }
	// Online setup: press and release the left button at a game position, as if the player had clicked there.
	void injectClick(int x, int y);
	void pump() override;
	void warpMouse(int x, int y) override;
	bool mousePos(int &x, int &y) override { x = _mx; y = _my; return true; }
	void waitUntil(int ticks) override;
	// Called for host hotkeys (F5-F8) instead of passing them to the game.
	void setHotkeyHandler(std::function<void(int fkey)> h) { _hotkey = std::move(h); }
	void setTitle(const std::string &t);
	// Modal overlay menu drawn over the frozen game picture. build() fills the rows (called again after every
	// action); act(row, delta) handles Enter/click (+1) and Left/Right (-1/+1) and returns true to close.
	// tick (optional) runs about every 100 ms while the menu is open; return 1 to rebuild the rows, 2 to close the menu.
	void menu(const std::string &title, const std::function<void(std::vector<MenuRow> &)> &build,
	          const std::function<bool(int row, int delta)> &act, const std::function<int()> &tick = nullptr);
	// Modal one-line text entry over the frozen game picture. Returns false if cancelled. secret shows * instead of text.
	// Game style: the online screens are drawn like the game's own dialogs (board backdrop, cream panel, teal buttons,
	// player cards with the four characters). Needs setSkin first; without it the plain overlay is used.
	void setSkin(const SkinImage &board, const SkinImage avatars[4]);
	// The "sending turn" screen: the store's computer with a green message and animated dots, shown until done() is true
	// (and at least minMs). Input is read and dropped; the window stays alive.
	void setComputer(const SkinImage &im, bool smooth);
	void sendingScreen(const std::function<bool()> &done, int minMs = 3000);
	// Update screens. computerScreen: the store's computer with a word on its monitor (DOWNLOADING, INSTALLING ...),
	// a line under it, and a progress bar when pct >= 0. step() is called every frame, fills those in and returns
	// true when the work is done. With cancellable, Esc or the Cancel button returns false.
	struct ComputerState { std::string glass, line, sub; int pct = -1; };
	bool computerScreen(const std::function<bool(ComputerState &)> &step, bool cancellable);
	// After a live game was left by a lost connection: the store's computer with two words on its glass, two lines of
	// news under it and a row of buttons. refresh() fills them in at the start and every few seconds. Returns the
	// chosen button (Enter / gamepad A / click), or the last one for Esc / gamepad B.
	struct ReconnectState { std::string glass1, glass2, line, sub; std::vector<std::string> buttons; };
	int reconnectScreen(const std::function<void(ReconnectState &)> &refresh);
	// What's new: the release notes as a newspaper page. editions[0] is the new version; the rest are listed below it.
	struct Edition { std::string version, date; std::vector<std::string> items; };
	void newspaper(const std::vector<Edition> &editions);
	void setGameStyle(bool on) { _gameStyle = on; }
	void captureF1(bool on) { _captureF1 = on; }
	// Local games use the game's own menu bar: Esc and the F-keys go to the game. Online games keep the host's keys.
	void gameMenu(bool on) { _gameMenu = on; }
	void setPromptLog(std::function<std::vector<std::string>()> f) { _promptLog = std::move(f); }   // lines shown above the typing box of the next prompt (the chat log), refreshed every frame
	void joystick(bool on) { _joyOn = on; }   // gamepad events for the game (replay rules 4; older online games get none)
	void chatKeys(bool on) { _chatKeys = on; }   // online games: Enter opens the chat box (hotkey 2), F2 the chat log (hotkey 3)
	void escToGame(bool on) override { _escGame = on; }
	bool pollRaw(InputEvent &out) override { pump(); if (_queue.empty()) return false; out = _queue.front(); _queue.erase(_queue.begin()); return true; }
	void hotkey(int k) override { if (_hotkey) _hotkey(k); }
	bool gameStyle() const { return _gameStyle && _board != nullptr; }
	// Character picker (game style): returns 0-3, or -1 if cancelled.
	int pickAvatar(const std::string &title, int current);
	bool prompt(const std::string &title, const std::string &label, std::string &value, bool secret = false, size_t maxLen = 64);
	// Game style dialog with several text boxes and a row of buttons (the account pages). Tab / Up / Down / Enter move
	// between boxes, Enter on the last box presses the first button. Returns the button pressed, or -1 for Esc.
	// message (red, optional) is shown under the title.
	struct FormField { std::string label, value; bool secret = false; size_t maxLen = 64; };
	int form(const std::string &title, std::vector<FormField> &fields, const std::vector<std::string> &buttons, const std::string &message = "", int startFocus = 0);   // startFocus: the box with the problem
	// The next rows built for the open menu are drawn as a small centred dialog (text lines, buttons side by side
	// when they fit). Set it from the menu's build function; every menu starts without it.
	void compactMenu(bool on) { _compact = on; }
	// Display: filter 0 Sharp (crisp whole pixels), 1 CRT, 2 CRT strong; scale 0 = auto (largest that fits),
	// 2..6 = a fixed whole-number size; square = square pixels instead of the original 4:3 monitor shape.
	// The picture is drawn by the shared CRT module: a GPU shader when OpenGL works, else a CPU filter.
	void setCrt(int mode);
	int crt() const { return _crtMode; }
	void setScale(int k);
	int scale() const { return _scaleSel; }
	int maxScale() const;
	void stepScale(int dir);       // Auto, 2x .. largest that fits
	void setSquare(bool on);
	bool square() const { return _square; }
	void toggleFullscreen();
	bool quitRequested() const { return _quit; }

	// Test control channel (JONES_CTL=<path>, Linux): commands are read from the FIFO <path>, one per line, at every
	// event loop (game, menus, prompts); each command's output goes to <path>.out followed by "done <n>". See sdl_ctl.cpp
	// and tools/jctl.sh. Status text (online state, dialog, week...) comes from the function given here.
	void ctlOpen(const std::string &path);
	void setCtlStatus(std::function<std::string()> f) { _ctlStatus = std::move(f); }

private:
	void ctlPoll();
	std::string ctlRun(const std::string &line);
	int _ctlFd = -1;
	long _ctlCount = 0;
	std::string _ctlBuf, _ctlOut, _ctlMenu, _ctlPick;
	std::function<std::string()> _ctlStatus;
	::_SDL_Joystick *_ctlJoy = nullptr;   // virtual gamepad for "pad" commands
	void toGame(int wx, int wy, int &gx, int &gy) const;
	void presentCrt();
	void dirtyFrame();
	void applyLogicalSize();
	void restoreLogical(int w, int h);
	SDL_Texture *makeTexture(const SkinImage &im);
	void drawBackdrop();
	void drawAvatar(int i, int x, int y, int w, int h);
	SDL_Texture *_board = nullptr, *_av[4] = {}, *_computer = nullptr;
	int _compW = 0, _compH = 0;
	bool _captureF1 = false, _gameMenu = false, _escGame = false, _chatKeys = false;
	bool _gameStyle = false, _compact = false;
	// Gamepad, read as joystick.drv reads a PC joystick: one event per change, buttons before the stick.
	struct _SDL_GameController *_pad = nullptr;
	bool _joyOn = true, _joyB1 = false, _joyB2 = false;
	int _joyDir = 0, _axX = 0, _axY = 0, _dpad = 0;
	void padEvent(const SDL_Event &ev);
	SDL_Window *_win = nullptr;
	SDL_Renderer *_ren = nullptr;
	SDL_Texture *_tex = nullptr;
	std::vector<uint32_t> _rgb;
	std::vector<InputEvent> _queue;
	int _mx = 160, _my = 100, _mods = 0;
	bool _quit = false;
	std::function<void(int)> _hotkey;
	std::function<std::vector<std::string>()> _promptLog;
	std::function<void(int)> _tickHook;
	std::function<void(long, const InputEvent *, int, int)> _tap;
	std::function<void(long, const InputEvent *, int, int)> _recTap;
	std::function<void(const uint32_t *, int, int)> _frameTap;
	std::vector<uint32_t> _grab;
	int _frameEvery = 100;
	uint64_t _lastGrab = 0;
	void show();   // SDL_RenderPresent, after handing the picture to the frame tap
	std::function<void()> _f10;
	bool _f10Watch = false;
	std::function<void(long)> _pollHook;
	std::function<bool(long, InputEvent &, int &, int &)> _source;
	bool _turbo = false, _ignoreInput = false;
	int _lastTicks = 0;
	uint64_t _lastShown = 0;
	long _polls = 0;
	int _rec = 0;
	int64_t _start = 0;   // real time (ms) at game tick 0; may be negative after the game clock ran ahead in turbo
	int _crtMode = 0, _scaleSel = 0;
	bool _square = false;
	void applyDisplay();
	std::vector<uint32_t> _crtOut;
	SDL_Texture *_crtTex = nullptr;
	int _crtTexW = 0, _crtTexH = 0;
};

} // namespace jones
