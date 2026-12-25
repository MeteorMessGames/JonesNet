// Software graphics state for the SCI kernels: 320x200 8-bit screen, picture planes, cast compositing.
#pragma once
#include <functional>
#include "gfx.h"
#include "resource.h"
#include <map>
#include <memory>

namespace jones {

struct Rect { int l = 0, t = 0, r = 0, b = 0; };

struct FontChar { int w = 0, h = 0; std::vector<uint8_t> rows; int stride = 0; };
struct Font {
	int height = 0, first = 0;
	std::vector<FontChar> chars;
	int charWidth(int c) const { c -= first; return c >= 0 && c < (int)chars.size() ? chars[c].w : 0; }
};

struct Port {
	Rect frame;        // outer rectangle in screen coordinates
	int ox = 0, oy = 0;  // origin of port coordinates
	int fore = 0, back = 255;
	int penX = 0, penY = 0, font = 0;
};

struct InputEvent {
	int type = 0;      // 0 none, 1 mouse down, 2 mouse up, 4 key down, 8 key up
	int message = 0;   // key code or mouse button
	int modifiers = 0;
	int x = 0, y = 0;
};

// What the host (SDL window or a headless test) provides.
class Frontend {
public:
	virtual ~Frontend() {}
	virtual void present(const uint8_t *screen, const Palette &pal) = 0;
	virtual bool pollEvent(InputEvent &e) = 0;
	virtual bool pollRaw(InputEvent &e) { return pollEvent(e); }   // the next real input, without it being logged or counted as a game poll (host-only screens)
	virtual void hotkey(int) {}                         // run one of the host's own hotkey actions (6 = settings menu)
	virtual void escToGame(bool) {}                     // while the game's own menu bar is open, Esc closes it instead of opening the host menu
	virtual void pump() {}                              // process OS events (mouse motion) without consuming game events
	virtual void warpMouse(int x, int y) { (void)x; (void)y; }   // the game moved the pointer (SetCursor x y)
	virtual bool mousePos(int &x, int &y) { (void)x; (void)y; return false; }   // current pointer position, game coordinates
	// Called after the game advanced its virtual 60 Hz clock; real hosts sleep until real time catches up.
	virtual void waitUntil(int ticks) { (void)ticks; }
	// Set by Graphics: redraws the last game frame with the pointer at its current position. Hosts call it every
	// display refresh while waiting, so the pointer moves at the display rate even though the game runs slower.
	std::function<void(float)> refreshPointer;   // argument: how far (0..1) through the current game frame we are
};

class Graphics {
public:
	explicit Graphics(const ResourceManager &rm);
	void setFrontend(Frontend *f);
	~Graphics();
	void refreshPointer(float t);   // present again between game frames: sprites eased toward their next position, pointer where the mouse is now

	// Smooth motion: the game moves sprites ~20 times a second; the host shows every display refresh. Each game frame
	// is recorded as a list of drawn cels, and the frames in between are drawn with each sprite part-way from its
	// previous position to its current one (the picture runs one game frame behind the game).
	struct DrawnCel { uint32_t key; int view, loop, cel, left, top, pri; bool mirror; };
	bool smooth = false;
	std::vector<DrawnCel> frameCur, framePrev;
	// Displayed text kept on top of the objects it was drawn over (Animate puts it back each frame); the eased frames
	// between game frames are rebuilt from bg and the objects, so they draw it again from here (screen offset, colour).
	std::vector<std::pair<size_t, uint8_t>> textOverlay;
	bool framesValid = false;
	void renderEased(float t);
	bool keepFrames = false;   // set while presenting our own interpolated frames
	Frontend *frontend() { return _fe; }

	const View *view(int n);
	int palGeneration = 1;
	// Called for every input event before the game sees it; returning false drops the event (used for house rules).
	std::function<bool(class Vm &, const InputEvent &)> eventFilter;
	bool menuBar = true;                                // the game's own top menu bar (Esc / click at the top / F-key shortcuts); off in online games, whose input log can't contain a modal menu
	std::function<void(int)> barAction;                 // online games: the bar is drawn from real input only and its choices run host screens (code in, nothing goes to the game)
	std::function<bool()> barAllowed;                  // ... and only while it is your own live turn
	std::function<bool()> removalTurn;                 // online: the turn that takes a forfeited player out, where the game's own Ctrl-Z (Delete Current Player) works
	std::function<void(bool)> soundHold;                // the game's clock stands still on a host screen: fade the sound out (true) and back in (false)
	std::function<void()> hostMenu;                     // adds a "Settings" menu to the bar that opens the host's settings
	std::function<bool()> needsRedraw;                  // polled from GetEvent: true when something drawn by toast changed on a still screen
	std::function<void(uint8_t *frame)> toast;          // drawn after overlay: short notices (chat) over the presented frame
	// The spoken line to show as text right now (empty text = none). Drawn as the floppy release printed it: in the
	// game's speech bubble (BubbleWindow, script 113), with the tail at the talker for the clerks' lines, or the same
	// bubble centred; the host fills in the game state the bubble is drawn from (read-only: nothing is drawn into the
	// game's own screen or palette).
	struct CaptionInfo {
		std::string text;
		bool tail = false;            // a clerk's line: the tail points at (tailX, tailY), tail cel tNum - 1
		int tNum = 0, tailX = 0, tailY = 0;
		int loop = 5;                 // view 0 loop: the colour scheme's corners and tails (global 513)
		int color = -1, back = -1;    // text and fill colours (palette indices); -1 = the script's palFIND colours
		int font = 1;                 // gUserFont
		bool drawTail = true;         // global 534 < 2
		std::string key() const { return text.empty() ? std::string() : text + "|" + std::to_string(tail ? tNum : 0) + "," + std::to_string(tailX) + "," + std::to_string(tailY) + "," + std::to_string(loop); }
	};
	std::function<CaptionInfo()> caption;
	std::string captionShown;                           // what present() drew last (GetEvent repaints a still screen when it changes)
	void drawCaption(uint8_t *frame, const std::string &text);   // fallback without view 0: a band along the bottom
	void drawBubble(uint8_t *frame, const CaptionInfo &c);
	void drawTextInto(uint8_t *frame, const std::string &s, int x, int y, int color, int fontNo);
	std::function<void(uint8_t *frame)> overlay;       // drawn over each presented frame (never over the game's own screen buffer)
	std::function<void(uint8_t *frame)> hostButtons;   // the host's own buttons on a game screen (online: DETAILS beside the goal meter's DONE)
	// A view cel in system palette indices (-1 = transparent), as it would be drawn now; false if missing.
	bool celPixels(int viewNo, int loop, int cel, std::vector<int> &px, int &w, int &h);
	std::function<void(class Vm &)> frameHook;         // called from GetEvent and Wait, inside the VM, to refresh what overlay will draw
	std::function<std::string(int player)> playerLabel; // name shown for player 1..4 (host sets it; default "PLAYER n")
	int zeroWaits = 0;                                  // counts zero-length waits (every third advances the clock); saved so replays match
	long long timeBase = 0;                             // wall-clock seconds the game's clock reads from; 0 = taken from the system clock at first use
	bool houseRules = false;                            // online games only: goal minimum and opponents' goal marks (hot-seat stays as the original plays)
	std::function<void(const std::string &)> notice;   // host shows a short message to the player (set by the host program)
	std::function<void(class Vm &)> waitHook;   // called from Wait (used to write saved games at the top of the game loop)
	bool dirty = true;   // something changed since the last present()
	const Font *font(int n);
	std::string text(int res, int index);   // string `index` of a text resource
	int textWidth(const std::string &s, int font);
	std::vector<std::string> wrapText(const std::string &s, int maxw, int font);
	void drawChar(const Font &f, int c, int x, int y, int color, bool grey = false);   // grey: dithered, as a disabled item (scidhv 2439:132e)
	std::vector<Port> ports{Port{{0, 0, kScreenW, kScreenH}, 0, 0, 0, 255, 0, 0, 0}};
	int curPort = 0;
	struct Saved { Rect r; int mask = 7; std::vector<uint8_t> scr, bgv, pr, bpr, bct; };   // mask: maps restored (1 visual, 2 priority, 4 control)
	std::map<int, Saved> saved;
	int nextSaved = 1;
	bool drawPic(int n);
	void present();
	// Picture transitions. The interpreter's DrawPic only draws into the bitmaps and records the style; the next Animate
	// (or a still screen waiting for input) shows the new picture with that style (interpreter seg 19DB). Each step
	// calls transitionTick, which advances the game clock one tick and waits for it, as the original's clock ran on
	// through a wipe. Without it the steps are not shown (headless runs).
	int showStyle = 0;                                  // DrawPic's last style; kept when DrawPic is given none
	bool transitionPending = false;
	int pendingPolls = 0;                               // GetEvent calls since the picture was drawn
	std::function<void()> transitionTick;
	void runTransition();
	void setCursor(int resNum);
	void flush() { _views.clear(); framesValid = false; }
	// Palette and per-view color mappings are part of a saved game (the pictures are redrawn from them).
	void saveState(std::vector<uint8_t> &out) const;
	void loadState(const uint8_t *&p, const uint8_t *end);

	// planes
	std::vector<uint8_t> screen, bg, bgPri, bgCtl, pri;   // screen = bg + cast; pri = priority of screen pixels
	Palette pal;
	bool picNotValid = true;
	int curPic = -1;
	int priBands[15] = {};
	int cursorX = 160, cursorY = 100;
	int cursorNum = -1, cursorHotX = 0, cursorHotY = 0;
	bool cursorVisible = true;
	InputEvent pending; bool hasPending = false;
	int ticks = 0, lastWait = 0;   // virtual 60 Hz clock; the host paces it against real time

	// Everything the game can change on screen and in its clock, for a look that must leave no trace (online: the
	// game's own goal or statistics screen opened during another player's turn, then put back exactly as it was).
	struct Snap {
		std::vector<uint8_t> screen, bg, bgPri, bgCtl, pri, cursor, shown;
		Palette pal, shownPal;
		bool picNotValid = true, transitionPending = false, cursorVisible = true, hasPending = false, framesValid = false;
		int curPic = -1, curPort = 0, nextSaved = 1, showStyle = 0, pendingPolls = 0, palGeneration = 1;
		int cursorX = 0, cursorY = 0, cursorNum = -1, cursorHotX = 0, cursorHotY = 0, ticks = 0, lastWait = 0, zeroWaits = 0;
		int priBands[15] = {};
		long long timeBase = 0;
		std::vector<Port> ports;
		std::map<int, Saved> saved;
		InputEvent pending;
		std::vector<DrawnCel> frameCur, framePrev;
		std::vector<std::pair<size_t, uint8_t>> textOverlay;
		std::map<int, int> merged;
		std::map<int, std::vector<uint8_t>> remap;
		std::string captionShown;
	};
	Snap snap() const;
	void restore(const Snap &s);
	void blitCel(const Cel &c, int x, int y, int priority, bool mirror, bool toBg, int viewNo = -1);
	int priorityForY(int y) const;

private:
	const ResourceManager &_rm;
	Frontend *_fe = nullptr;
	std::map<int, std::unique_ptr<View>> _views;
	std::map<int, int> _merged;
	std::map<int, std::vector<uint8_t>> _remap;   // per view: its palette index -> system palette index
	std::vector<uint8_t> _cursor, _withCursor;
	std::vector<uint8_t> _shown;   // the last frame put on the display, and its palette (what a transition starts from)
	Palette _shownPal;
	bool _inTransition = false;
	const uint8_t *composeFrame();   // screen with the overlays, caption, toast and pointer drawn over it
	std::map<int, std::unique_ptr<Font>> _fonts;
};

class Vm;
void registerGraphicsKernels(Vm &vm, Graphics &g);

} // namespace jones
