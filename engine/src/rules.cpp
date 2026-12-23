// House rules that sit on top of the original game without changing its data: they watch the game's own objects
// and veto input events that would break a rule.
//
// Goal points: whoever sets goals after the first player must use at least as many goal points (the total of the four
// sliders, shown as "Goal Points = N") as the first player did, so a later player can't pick easier goals.
#include <cstdlib>
#include "font5x7.h"
#include "graphics.h"
#include "kernels.h"
#include "log.h"
#include "vm.h"
#include <algorithm>
#include <cstring>

namespace jones {
namespace {

const int kGlobalCurrentPlayer = 507;   // 0 for player 1, 1 for player 2 ... while players set up

struct GoalRule {
	bool known[4] = {false, false, false, false};   // which players have confirmed their goals
	int vals[4][4] = {};                            // their levels: wealth, happiness, education, career
	int total(int p) const { return vals[p][0] + vals[p][1] + vals[p][2] + vals[p][3]; }
	int firstTotal() const { return known[0] ? total(0) : 0; }
	struct Mark { int x, y, player; };              // where an earlier player set one goal (screen coordinates)
	std::vector<Mark> marks;
	std::string needText;                           // "Need 250   You 300"
	int panelX = -1, panelY = -1;                   // a point of the goal panel's own blue (between two sliders)
	std::vector<std::pair<int, std::string>> key;   // (player, short name) for the colour key
	void clearPanel() { marks.clear(); key.clear(); needText.clear(); panelX = panelY = -1; }
	uint16_t cachedScreenSeg = 0xffff;  // segment of the script that owns the goal screen, once recognised
	Value stars[4], button;
	bool found = false;
	uint16_t winTop = 0, winLeft = 0;
};

const int kBannerFont = 0;   // the lettering of the goal screen ("Goal Points = 100")

ScriptRT *scriptOfSeg(Vm &v, uint16_t seg) {
	for (auto &e : v.resources().entries()) {
		if (strcmp(resTypeName(e.type), "script")) continue;
		ScriptRT *sc = v.loadScript((uint16_t)e.number);
		if (sc && sc->seg == seg) return sc;
	}
	return nullptr;
}

std::string objName(Vm &v, Obj *o) { return o->props.size() > 3 ? v.readString(o->props[3]) : std::string(); }

// Recognises the "set your goals" screen: the current dialog (global 502) owns four slider objects and a button.
bool locate(Vm &v, GoalRule &r) {
	Value screen = v.global(502);
	if (screen.isZero()) { r.found = false; r.cachedScreenSeg = 0xffff; return false; }
	Obj *so = v.objectAt(screen);
	if (!so) return false;
	if (r.found && r.cachedScreenSeg == screen.seg) return true;
	r.found = false;
	ScriptRT *sc = scriptOfSeg(v, screen.seg);
	if (!sc) return false;
	static const char *names[4] = {"wealthStar", "happyStar", "educationStar", "careerStar"};
	int got = 0;
	bool btn = false;
	for (auto &kv : sc->objs) {
		Obj *o = kv.second.get();
		std::string n = objName(v, o);
		Value val; val.seg = sc->seg; val.off = kv.first;
		for (int i = 0; i < 4; i++) if (n == names[i]) { r.stars[i] = val; got++; }
		if (n == "exButton") { r.button = val; btn = true; }
	}
	if (got != 4 || !btn) return false;
	r.winTop = (uint16_t)v.send(screen, "nsTop").s();
	r.winLeft = (uint16_t)v.send(screen, "nsLeft").s();
	r.cachedScreenSeg = screen.seg;
	r.found = true;
	LOGI("rules: recognised the goal-setting screen (script %u)", sc->s.number);
	return true;
}

int goalTotal(Vm &v, GoalRule &r) {
	int t = 0;
	for (auto &s : r.stars) t += v.send(s, "goalValue").s();
	return t;
}

} // namespace

void registerRules(Vm &vm, Graphics &gfx) {
	auto rule = std::make_shared<GoalRule>();
	vm.addStateProvider(
		[rule](std::vector<uint8_t> &out) {
			for (int p = 0; p < 4; p++) { out.push_back(rule->known[p] ? 1 : 0); for (int k = 0; k < 4; k++) out.push_back((uint8_t)rule->vals[p][k]); }
		},
		[rule](const uint8_t *&p, const uint8_t *end) {
			for (int i = 0; i < 4; i++) { rule->known[i] = false; for (int k = 0; k < 4; k++) rule->vals[i][k] = 0; }
			if (end - p >= 20) {
				for (int i = 0; i < 4; i++) { rule->known[i] = p[0] != 0; for (int k = 0; k < 4; k++) rule->vals[i][k] = p[1 + k]; p += 5; }
			}
			rule->found = false;
			rule->clearPanel();
		});
	Vm *V = &vm;
	Graphics *G = &gfx;
	// While the goal screen is up, show what the players before you chose (refreshed here, inside the VM; drawn by overlay).
	gfx.frameHook = [rule, V, G](Vm &v) {
		rule->clearPanel();
		if (!G->houseRules) return;
		if (v.global(502).isZero() || !locate(v, *rule)) return;
		int player = v.global(kGlobalCurrentPlayer).s();
		if (player < 1 || player > 3) return;
		// Each slider's track rectangle (window-relative) gives its column and the height of a value.
		int cx[4], bottom[4], travel[4];
		for (int k = 0; k < 4; k++) {
			int l = v.send(rule->stars[k], "nsLeft").s(), r = v.send(rule->stars[k], "nsRight").s();
			int t = v.send(rule->stars[k], "nsTop").s(), b = v.send(rule->stars[k], "nsBottom").s();
			cx[k] = (l + r) / 2 + rule->winLeft;
			bottom[k] = b + rule->winTop - 4;       // star centre at value 0
			travel[k] = (b - t) - 11;                // centre travel from 0 to 100
		}
		for (int p = 0; p < player; p++) {
			if (!rule->known[p]) continue;
			std::string name = G->playerLabel ? G->playerLabel(p + 1) : std::string();   // hot-seat players have no names: just the number
			if (name.size() > 7) name.resize(7);
			rule->key.push_back({p, name});
			for (int k = 0; k < 4; k++) rule->marks.push_back({cx[k], bottom[k] - rule->vals[p][k] * travel[k] / 100, p});
		}
		if (rule->key.empty()) return;
		rule->needText = "Need " + std::to_string(rule->firstTotal()) + "   You " + std::to_string(goalTotal(v, *rule));
		rule->panelX = (cx[0] + cx[1]) / 2; rule->panelY = bottom[0] - travel[0] / 2;
	};
	gfx.overlay = [rule, G](uint8_t *frame) {
		if (!G->houseRules || rule->key.empty()) return;
		// Player colours, mapped to the nearest entry of whatever palette the game has loaded right now.
		static const int rgb[4][3] = {{230, 230, 230}, {20, 170, 60}, {250, 140, 10}, {250, 230, 20}};   // white, green, orange, yellow: all present in the goal screen palette, all light enough for black digits
		uint8_t col[4];
		for (int p = 0; p < 4; p++) {
			int best = 1 << 30; col[p] = 255;
			for (int i = 1; i < 255; i++) {
				int dr = G->pal.r[i] - rgb[p][0], dg = G->pal.g[i] - rgb[p][1], db = G->pal.b[i] - rgb[p][2];
				int d = dr * dr + dg * dg + db * db;
				if (d < best) { best = d; col[p] = (uint8_t)i; }
			}
		}
		// Top strip, black like the screen's frame, edged like the game's panels (a light rim inside a black line), the
		// game's own lettering in white. Left: each earlier player's badge and name; right: the minimum and your total.
		auto nearest = [&](int r, int g, int b) {
			int best = 1 << 30; uint8_t c = 0;
			for (int i = 1; i < 255; i++) {
				int dr = G->pal.r[i] - r, dg = G->pal.g[i] - g, db = G->pal.b[i] - b;
				int d = dr * dr + dg * dg + db * db;
				if (d < best) { best = d; c = (uint8_t)i; }
			}
			return c;
		};
		auto shade = [&](uint8_t c, int pct) {   // the palette colour nearest to c made lighter (pct > 100) or darker
			auto f = [&](int x) { x = x * pct / 100; return x > 255 ? 255 : x; };
			return nearest(f(G->pal.r[c]) + (pct > 100 ? 30 : 0), f(G->pal.g[c]) + (pct > 100 ? 30 : 0), f(G->pal.b[c]) + (pct > 100 ? 30 : 0));
		};
		uint8_t blue = rule->panelX >= 0 ? frame[rule->panelY * 320 + rule->panelX] : nearest(80, 112, 224);
		uint8_t black = nearest(0, 0, 0), white = nearest(255, 255, 255);
		uint8_t rimLight = shade(blue, 130), rimDark = shade(blue, 55);
		// a badge like the game's "2" tiles: the colour, a light top-left edge, a dark bottom-right edge, a black outline
		auto badge = [&](int x0, int y0, int x1, int y1, uint8_t c) {
			fillRect(frame, x0, y0, x1, y1, black);
			fillRect(frame, x0 + 1, y0 + 1, x1 - 1, y1 - 1, shade(c, 55));
			fillRect(frame, x0 + 1, y0 + 1, x1 - 2, y1 - 2, shade(c, 135));
			fillRect(frame, x0 + 2, y0 + 2, x1 - 2, y1 - 2, c);
		};
		const int font = kBannerFont, top = 1, bottom = 16;   // the strip covers rows 1..16 (the map's top edge)
		fillRect(frame, 1, top, 318, bottom, black);
		fillRect(frame, 2, top + 1, 317, bottom - 1, rimLight);
		fillRect(frame, 3, top + 2, 317, bottom - 1, rimDark);
		fillRect(frame, 3, top + 2, 316, bottom - 2, black);
		const int ty = top + 4;
		int needW = G->textWidth(rule->needText, font);
		G->drawTextInto(frame, rule->needText, 316 - 5 - needW, ty, white, font);
		int x = 7;
		int room = 316 - 5 - needW - 14 - x;   // keep the names clear of the minimum
		for (auto &kv : rule->key) {
			int each = room / (int)rule->key.size() - 16;
			std::string t = kv.second.empty() ? std::string("Player") : kv.second;
			while (t.size() > 1 && G->textWidth(t, font) > each) t.pop_back();
			badge(x, ty - 1, x + 10, ty + 9, col[kv.first]);
			drawText5x7(frame, x + 3, ty + 1, std::to_string(kv.first + 1), black);
			G->drawTextInto(frame, t, x + 14, ty, white, font);
			x += 14 + G->textWidth(t, font) + 14;
		}
		// Marks on the meters: a numbered badge with a point at the bar, players 1 and 3 from the left, 2 from the right. A
		// badge that would cover another one at its bar goes to the other side, else just below (or above) it: never
		// further out, where it would run into the next meter.
		const int w = 9, h = 11, gap = 2;   // badge width and height; the point's length
		struct Placed { int x, y; bool left; };
		std::vector<Placed> placed;
		auto clash = [&](int x, int y, bool left) {
			for (auto &q : placed) if (q.x == x && q.left == left && std::abs(q.y - y) < h) return true;
			return false;
		};
		for (auto &m : rule->marks) {
			bool left = m.player % 2 == 0;
			int y = m.y;
			if (clash(m.x, y, left)) {
				if (!clash(m.x, y, !left)) left = !left;
				else for (int step = 1; step < 4; step++) {
					if (!clash(m.x, m.y + step * h, left)) { y = m.y + step * h; break; }
					if (!clash(m.x, m.y - step * h, left)) { y = m.y - step * h; break; }
				}
			}
			placed.push_back({m.x, y, left});
			int x0 = left ? m.x - 4 - gap - w : m.x + 4 + gap;
			int y0 = y - h / 2;
			badge(x0, y0, x0 + w - 1, y0 + h - 1, col[m.player]);
			for (int i = 0; i < gap; i++) {   // the point, black, at the badge's middle row
				int px = left ? x0 + w + i : x0 - 1 - i;
				for (int dy = -1 + i; dy <= 1 - i; dy++) if (px >= 0 && px < 320 && y + dy >= 0 && y + dy < 200) frame[(y + dy) * 320 + px] = black;
			}
			drawText5x7(frame, x0 + 2, y0 + 2, std::to_string(m.player + 1), black);
		}
	};
	gfx.eventFilter = [rule, G](Vm &v, const InputEvent &e) {
		if (!G->houseRules) return true;
		if (v.global(502).isZero()) return true;
		if (!locate(v, *rule)) return true;
		// Does this event press the screen's NEXT / PLAY button (mouse press or release over it, or Enter)?
		int l = v.send(rule->button, "nsLeft").s() + rule->winLeft, t = v.send(rule->button, "nsTop").s() + rule->winTop;
		int r = v.send(rule->button, "nsRight").s() + rule->winLeft, b = v.send(rule->button, "nsBottom").s() + rule->winTop;
		bool press = (e.type == 1 || e.type == 2) && e.x >= l && e.x <= r && e.y >= t && e.y <= b;
		bool enter = e.type == 4 && e.message == 13;
		if (!press && !enter) return true;
		int player = v.global(kGlobalCurrentPlayer).s();
		if (player < 0 || player > 3) return true;
		int total = goalTotal(v, *rule);
		int need = rule->firstTotal();
		if (player > 0 && need > 0 && total < need) {
			LOGI("rules: player %d chose %d goal points, below the first player's %d: refused", player + 1, total, need);
			if (e.type != 2 && G->notice)
				G->notice("Player 1 used " + std::to_string(need) + " goal points.\nYou chose " + std::to_string(total) +
				          ": use at least " + std::to_string(need) + ".");
			return false;
		}
		if (e.type != 2) {   // confirmed: remember this player's levels for the others to see
			for (int k = 0; k < 4; k++) rule->vals[player][k] = v.send(rule->stars[k], "goalValue").s();
			rule->known[player] = true;
			LOGI("rules: player %d confirmed goals %d/%d/%d/%d (%d points)", player + 1, rule->vals[player][0], rule->vals[player][1], rule->vals[player][2], rule->vals[player][3], rule->total(player));
		}
		return true;
	};
}

} // namespace jones
