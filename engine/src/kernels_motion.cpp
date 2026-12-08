// Movement and control-map kernels: InitBresen / DoBresen (the Motion classes), OnControl,
// MapKeyToDir, EditControl, DeviceInfo.
#include "graphics.h"
#include "kernels.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#ifdef _WIN32
#include <direct.h>
#endif
#include <map>

namespace jones {
namespace {

int P(Vm &v, Value o, const char *n) { return v.send(o, n).s(); }
void SP(Vm &v, Value o, const char *n, int x) { v.send(o, n, {I(x)}); }

struct Track { int sx, sy; };   // where the current movement started

} // namespace

void registerMotionKernels(Vm &vm, Graphics &g) {
	Graphics *G = &g;
	auto tracks = std::make_shared<std::map<uint32_t, Track>>();
	auto key = [](Value v) { return ((uint32_t)v.seg << 16) | v.off; };

	// The mover walks its client from the current position to (x, y) along the longer axis, taking
	// xStep (or yStep) pixels per step and keeping the other axis proportional.
	vm.setKernel("InitBresen", [tracks, key](Vm &v, int argc, Value *a) {
		Value mover = a[0], client = v.send(mover, "client");
		int factor = argc > 1 ? a[1].s() : 1;
		int cx = P(v, client, "x"), cy = P(v, client, "y");
		int tx = P(v, mover, "x"), ty = P(v, mover, "y");
		int xs = std::max(1, P(v, client, "xStep") * factor), ys = std::max(1, P(v, client, "yStep") * factor);
		int dx = tx - cx, dy = ty - cy;
		bool xAxis = std::abs(dx) >= std::abs(dy);
		(*tracks)[key(mover)] = Track{cx, cy};
		SP(v, mover, "b-xAxis", xAxis);
		SP(v, mover, "dx", xAxis ? (dx < 0 ? -xs : xs) : 0);
		SP(v, mover, "dy", xAxis ? 0 : (dy < 0 ? -ys : ys));
		SP(v, mover, "b-i1", 0);   // major-axis distance travelled so far
		return Value();
	});

	vm.setKernel("DoBresen", [tracks, key](Vm &v, int, Value *a) {
		Value mover = a[0], client = v.send(mover, "client");
		int sig = P(v, client, "signal");
		SP(v, client, "signal", sig & ~0x0400);
		int cnt = P(v, mover, "b-moveCnt") + 1;
		int speed = P(v, client, "moveSpeed");
		if (speed < cnt) {
			cnt = 0;
			auto it = tracks->find(key(mover));
			if (it == tracks->end()) { SP(v, mover, "b-moveCnt", cnt); return Value(); }
			Track t = it->second;
			int tx = P(v, mover, "x"), ty = P(v, mover, "y");
			int cx = P(v, client, "x"), cy = P(v, client, "y");
			SP(v, mover, "xLast", cx); SP(v, mover, "yLast", cy);
			bool xAxis = P(v, mover, "b-xAxis") != 0;
			int major = xAxis ? tx - t.sx : ty - t.sy, minor = xAxis ? ty - t.sy : tx - t.sx;
			int step = std::abs(xAxis ? P(v, mover, "dx") : P(v, mover, "dy"));
			int done = P(v, mover, "b-i1") + step;
			int nx, ny;
			if (done >= std::abs(major)) { nx = tx; ny = ty; }
			else {
				int mj = major < 0 ? -done : done;
				int mn = major ? (int)((long)minor * done / std::abs(major)) : 0;
				if (minor < 0 && major != 0) mn = -(int)((long)(-minor) * done / std::abs(major));
				if (xAxis) { nx = t.sx + mj; ny = t.sy + mn; } else { ny = t.sy + mj; nx = t.sx + mn; }
			}
			SP(v, mover, "b-i1", done);
			SP(v, client, "x", nx); SP(v, client, "y", ny);
			if (v.respondsTo(client, (uint16_t)v.selectorId("cantBeHere")) && v.send(client, "cantBeHere").s() != 0) {
				SP(v, client, "x", cx); SP(v, client, "y", cy);
				SP(v, mover, "b-i1", done - step);
				SP(v, client, "signal", P(v, client, "signal") | 0x0400);
			}
			SP(v, mover, "b-moveCnt", cnt);
			if (P(v, client, "x") == tx && P(v, client, "y") == ty) v.send(mover, "moveDone");
			return Value();
		}
		SP(v, mover, "b-moveCnt", cnt);
		return Value();
	});

	vm.setKernel("OnControl", [G](Vm &, int argc, Value *a) {
		int which = a[0].s(), l, t, r, b;
		if (argc >= 5) { l = a[1].s(); t = a[2].s(); r = a[3].s() + 1; b = a[4].s() + 1; }
		else { l = a[1].s(); t = a[2].s(); r = l + 1; b = t + 1; }
		l = std::max(0, l); t = std::max(0, t); r = std::min(kScreenW, r); b = std::min(kScreenH, b);
		int bits = 0;
		const std::vector<uint8_t> &plane = which == 4 ? G->bgCtl : which == 2 ? G->bgPri : G->bg;
		for (int y = t; y < b; y++)
			for (int x = l; x < r; x++) bits |= 1 << (plane[(size_t)y * kScreenW + x] & 15);
		return I(bits);
	});

	vm.setKernel("MapKeyToDir", [](Vm &v, int, Value *a) {
		Value ev = a[0];
		if (v.send(ev, "type").s() != 4) return I(0);
		int dir = 0;
		switch (v.send(ev, "message").off) {
		case 0x4800: dir = 1; break;
		case 0x4d00: dir = 3; break;
		case 0x5000: dir = 5; break;
		case 0x4b00: dir = 7; break;
		default: break;
		}
		if (!dir) return I(0);
		v.send(ev, "type", {I(0x40)});
		v.send(ev, "message", {I(dir)});
		return I(1);
	});

	// DeviceInfo, as the interpreter's (scidhv.exe 1299:015c, a 9-entry jump table) does it. A "device" is a DOS drive
	// ("C:"). Jones calls 0-3 to ask for the save disk only when the save folder is on a floppy (A: or B:), and 5 for the
	// save drive at the title menu. Our saves go through the host's own list, so 5 answers 0 ("none"), which keeps the
	// script on its fallback path.
	vm.setKernel("DeviceInfo", [](Vm &v, int argc, Value *a) -> Value {
		if (argc < 1) return I(0);
		auto current = []() -> std::string {
		#ifdef _WIN32
			int d = _getdrive();
			if (d > 0) return std::string(1, (char)('A' + d - 1)) + ":";
		#endif
			return "C:";
		};
		auto upper = [](std::string s) { for (char &c : s) c = (char)std::toupper((unsigned char)c); return s; };
		switch (a[0].s()) {
		case 0: {   // the drive of a path: its "X:" prefix, else the current drive
			if (argc < 3) return I(0);
			std::string p = v.readString(a[1]);
			v.writeString(a[2], p.size() >= 2 && p[1] == ':' ? p.substr(0, 2) : current());
			return a[2];
		}
		case 1:     // the current drive
			if (argc < 2) return I(0);
			v.writeString(a[1], current());
			return a[1];
		case 2:     // two devices are the same
			if (argc < 3) return I(0);
			return I(upper(v.readString(a[1])) == upper(v.readString(a[2])) ? 1 : 0);
		case 3: {   // a floppy drive
			if (argc < 2) return I(0);
			std::string d = upper(v.readString(a[1]));
			return I(d == "A:" || d == "B:" ? 1 : 0);
		}
		case 5: return I(0);   // the drive the game was told to save on (a command-line setting); none
		case 6: return I(1);
		default: return I(0);  // 4 does nothing; 7 and 8 (save file names) are never called by Jones
		}
	});

	vm.setKernel("EditControl", [G](Vm &v, int, Value *a) {
		Value o = a[0];
		if (!o.isInt() && v.send(o, "type").s() == 3 && a[1].off) {
			Value ev = a[1];
			Value txt = v.send(o, "text");
			std::string s = v.readString(txt);
			int cur = std::min<int>(v.send(o, "cursor").s(), (int)s.size());
			int max = v.send(o, "max").s();
			if (v.send(ev, "type").s() == 4) {
				int m = v.send(ev, "message").s();
				if (m == 8) { if (cur > 0) { s.erase(cur - 1, 1); cur--; } }
				else if (m == 0x4b00) cur = std::max(0, cur - 1);
				else if (m == 0x4d00) cur = std::min<int>((int)s.size(), cur + 1);
				else if (m == 0x5300) { if (cur < (int)s.size()) s.erase(cur, 1); }
				else if (m >= 32 && m < 127 && (int)s.size() < max) { s.insert(cur, 1, (char)m); cur++; }
				v.writeString(txt, s);
				v.send(o, "cursor", {I(cur)});
			}
			v.send(o, "draw");
		}
		(void)G;
		return Value();
	});
}

} // namespace jones
