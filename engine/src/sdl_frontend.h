// SDL2 host: window, 8-bit to RGB presentation, keyboard/mouse events, pacing to the 60 Hz game clock.
#pragma once
#include "graphics.h"
#include <algorithm>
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
	void hurry(int ms) { if (!_turbo) _start -= ms; }   // the next frames come ms sooner (a live watcher catching up gently)
	void flushInput() { _queue.clear(); }
	// Online, while another player's turn plays: the middle button opens the game's own goal meter (1) and the right
	// button its statistics (2), for a look that is undone afterwards (the host's peek handler does that). The request
	// is taken in pump() and carried out at the next safe point (servicePeek: the start of a poll, or a wait for the
	// other player's moves), never in the middle of a kernel call. While it runs (beginPeek .. endPeek) the game is
	// fed live from the keyboard and mouse: the replay's source, poll hook, taps and the sound clock are passed by,
	// and its poll count, clock and pacing are put back afterwards.
	void setPeek(std::function<void(int)> p) { _peek = std::move(p); }
	void servicePeek();
	bool peeking() const { return _peeking; }
	struct PeekSave { long polls = 0; int lastTicks = 0; int64_t start = 0; bool turbo = false, ignoreInput = false; int mx = 0, my = 0; std::vector<InputEvent> queue; };
	void beginPeek(PeekSave &s);
	void endPeek(const PeekSave &s);
	// A button the host draws on a game screen (online: DETAILS beside the goal meter's DONE), at game coordinates.
	// It behaves as the game's own buttons: held while the left button is down on it (released off it: nothing),
	// acts on release over it. Its clicks never reach the game.
	void setHostButton(int x, int y, int w, int h, std::function<bool()> visible, std::function<void()> action, std::function<void()> changed) {
		_hb = HostButton{x, y, w, h, std::move(visible), std::move(action), std::move(changed)};
	}
	bool hostButtonHeld() const { return _hb.held; }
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
	// The online game-over screen: the title logo, Jones leaping (the win scene's figure) and its stars, from the game files.
	void setGameOverArt(const SkinImage &logo, const SkinImage &jones, const SkinImage stars[5]);
	struct Standing { std::string name; int pct[4] = {0, 0, 0, 0}; bool winner = false, outOfTime = false; };
	// GAME OVER, who won, in which week, and every player's goals at the end; until OK (Enter, Esc or a click).
	// forfeit: the name of the player whose clock ran out, when that ended the game (take-a-turn).
	void gameOverScreen(const std::string &winner, int week, const std::vector<Standing> &rows, const std::string &forfeit = "");
	void sendingScreen(const std::function<bool()> &done, int minMs = 3000, int quietMs = 0);   // quietMs: the game picture stays up this long first (shown only if it takes longer)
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
	// Online: true while the turn being played takes a forfeited player out; Ctrl-Z then reaches the game (its Delete Current Player).
	void removalKey(std::function<bool()> f) { _removalKey = std::move(f); }
	void setPromptLog(std::function<std::vector<std::string>()> f) { _promptLog = std::move(f); }   // lines shown above the typing box of the next prompt (the chat log), refreshed every frame
	void joystick(bool on) { _joyOn = on; }   // gamepad events for the game (replay rules 4; older online games get none)
	void chatKeys(bool on) { _chatKeys = on; if (!on) closeChat(); }   // online games: Enter opens the chat box (hotkey 2), F2 the chat log (hotkey 3)
	// In-game chat box (online games, with a send function set): Enter opens it over the running game, typed keys and
	// the mouse wheel go to it (the game keeps the mouse), Enter sends, Esc closes. The host draws it from chatBox().
	struct ChatBox { bool open = false; std::string text; int scroll = 0; };   // scroll: lines back from the newest
	void setChatSend(std::function<void(const std::string &)> f) { _chatSend = std::move(f); if (!_chatSend) closeChat(); }
	const ChatBox &chatBox() const { return _chatBox; }
	void clampChatScroll(int maxScroll) { _chatBox.scroll = std::max(0, std::min(_chatBox.scroll, maxScroll)); }
	void closeChat() { _chatBox.open = false; _chatBox.text.clear(); _chatBox.scroll = 0; }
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
	// Whether the mouse wheel scrolls the game's open list (it is sent as Up/Down arrow keys; on the board those keys
	// move the pointer from building to building, so only while a scrolling list is open).
	void setWheelScrolls(std::function<bool()> f) { _wheelScrolls = std::move(f); }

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
	void hostLogical(int w, int h);   // a host screen's logical size; with CRT on, 640x480 screens draw into _hostTex
	void presentHost();
	void currentLogical(int &w, int &h);
	void presentWindow();
	void syncWindowSize();
	int _seenWinW = 0, _seenWinH = 0, _seenOutW = 0, _seenOutH = 0;   // syncWindowSize: sizes at the last present
	SDL_Texture *_hostTex = nullptr, *_hostOutTex = nullptr;
	bool _hostOn = false;
	int _hostOutW = 0, _hostOutH = 0;
	std::vector<uint32_t> _hostPx, _hostOut;
	void dirtyFrame();
	void applyLogicalSize();
	void restoreLogical(int w, int h);
	SDL_Texture *makeTexture(const SkinImage &im);
	void drawBackdrop();
	void drawAvatar(int i, int x, int y, int w, int h);
	SDL_Texture *_board = nullptr, *_av[4] = {}, *_computer = nullptr;
	SDL_Texture *_goLogo = nullptr, *_goJones = nullptr, *_goStar[5] = {};
	int _goLogoW = 0, _goLogoH = 0, _goJonesW = 0, _goJonesH = 0, _goStarW = 0, _goStarH = 0;
	int _compW = 0, _compH = 0;
	bool _captureF1 = false, _gameMenu = false, _escGame = false, _chatKeys = false;
	std::function<bool()> _removalKey;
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
	std::function<void(int)> _peek;
	bool _peeking = false;
	int _peekWanted = 0;
	struct HostButton {
		int x = 0, y = 0, w = 0, h = 0;
		std::function<bool()> visible;
		std::function<void()> action, changed;
		bool armed = false, held = false;
		bool inside(int px, int py) const { return px >= x && px < x + w && py >= y && py < y + h; }
	} _hb;
	int _mx = 160, _my = 100, _mods = 0;
	bool _quit = false;
	std::function<void(int)> _hotkey;
	std::function<std::vector<std::string>()> _promptLog;
	std::function<void(const std::string &)> _chatSend;
	ChatBox _chatBox;
	bool chatBoxEvent(const SDL_Event &ev);   // true when the open chat box took the event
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
	std::function<bool()> _wheelScrolls;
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
