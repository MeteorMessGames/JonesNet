// House rules that sit on top of the original game without changing its data: they watch the game's own objects
// and veto input events that would break a rule.
//
// Goal points: whoever sets goals after the first player must use at least as many goal points (the total of the four
// sliders, shown as "Goal Points = N") as the first player did, so a later player can't pick easier goals.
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
	std::string needText;                           // "NEED AT LEAST 250 - YOU 300"
	std::vector<std::pair<int, std::string>> key;   // (player, short name) for the colour key
	void clearPanel() { marks.clear(); key.clear(); needText.clear(); }
	uint16_t cachedScreenSeg = 0xffff;  // segment of the script that owns the goal screen, once recognised
	Value stars[4], button;
	bool found = false;
	uint16_t winTop = 0, winLeft = 0;
};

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
		rule->needText = "NEED " + std::to_string(rule->firstTotal()) + "  YOU " + std::to_string(goalTotal(v, *rule));
	};
	gfx.overlay = [rule, G](uint8_t *frame) {
		if (!G->houseRules || rule->key.empty()) return;
		// Player colours, mapped to the nearest entry of whatever palette the game has loaded right now.
		static const int rgb[4][3] = {{0, 0, 0}, {20, 170, 60}, {250, 140, 10}, {250, 230, 20}};   // black, green, orange, yellow: all present in the goal screen palette
		uint8_t col[4];
		for (int p = 0; p < 4; p++) {
			int best = 1 << 30; col[p] = 255;
			for (int i = 1; i < 255; i++) {
				int dr = G->pal.r[i] - rgb[p][0], dg = G->pal.g[i] - rgb[p][1], db = G->pal.b[i] - rgb[p][2];
				int d = dr * dr + dg * dg + db * db;
				if (d < best) { best = d; col[p] = (uint8_t)i; }
			}
		}
		// top strip: colour key and the minimum
		fillRect(frame, 2, 2, 317, 14, 255);
		fillRect(frame, 3, 3, 316, 13, 0);
		int x = 7;
		int avail = 316 - 3 - 6 * (int)rule->needText.size() - 10 - x;
		int nameChars = std::max(2, std::min(7, (avail / (int)rule->key.size() - 29) / 6));   // keep the key clear of the minimum
		for (auto &kv : rule->key) {
			fillRect(frame, x - 1, 4, x + 6, 11, 255);   // outlined so a black swatch still shows on the black strip
			fillRect(frame, x, 5, x + 5, 10, col[kv.first]);
			std::string t = std::to_string(kv.first + 1) + (kv.second.empty() ? "" : " " + kv.second.substr(0, nameChars));
			drawText5x7(frame, x + 9, 5, t, 255);
			x += 9 + 6 * (int)t.size() + 8;
		}
		drawText5x7(frame, 316 - 6 * (int)rule->needText.size() - 3, 5, rule->needText, 255);
		// Marks on the meters: players 1 and 3 point in from the left, 2 and 4 from the right. With two earlier players
		// each mark carries its number; with three there is only room for the colour (the key above names them).
		const bool digits = rule->key.size() <= 2;
		auto triangle = [&](int base, int y, bool left, uint8_t c, int grow) {   // base is 7 rows tall, narrowing to a point at the bar
			for (int i = -grow; i < 6 + grow; i++) {
				int half = (3 - (i < 0 ? 0 : i) / 2) + grow;
				int px = base + (left ? i : -i);
				for (int dy = -half; dy <= half; dy++)
					if (px >= 0 && px < 320 && y + dy >= 0 && y + dy < 200) frame[(y + dy) * 320 + px] = c;
			}
		};
		for (auto &m : rule->marks) {
			bool left = m.player % 2 == 0;
			int slot = digits ? 0 : m.player / 2;   // 0 near the bar, 1 one mark further out
			int base = m.x + (left ? -3 - 6 : 3 + 6) + (left ? -1 : 1) * slot * 8;
			triangle(base, m.y, left, 255, 1);
			triangle(base, m.y, left, col[m.player], 0);
			if (digits) drawText5x7(frame, left ? base - 7 : base + 3, m.y - 3, std::to_string(m.player + 1), 255);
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
