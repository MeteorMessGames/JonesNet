#include <dirent.h>
#include <sys/stat.h>
#include <map>
#include <memory>
// Graphics, text, window, event and cast kernels.
#include "graphics.h"
#include "log.h"
#include "kernels.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <ctime>
#include <thread>

namespace jones {
namespace {

int prop(Vm &v, Value o, const char *name) { return v.send(o, name).s(); }
void setProp(Vm &v, Value o, const char *name, int val) { v.send(o, name, {I(val)}); }

Rect clipRect(Rect r) {
	r.l = std::max(0, r.l); r.t = std::max(0, r.t);
	r.r = std::min(kScreenW, r.r); r.b = std::min(kScreenH, r.b);
	return r;
}

// Graph(subop, ...) rectangles are top, left, bottom, right in port coordinates.
Rect portRect(Graphics &g, Value *a) {
	Port &p = g.ports[g.curPort];
	return Rect{a[1].s() + p.ox, a[0].s() + p.oy, a[3].s() + p.ox, a[2].s() + p.oy};
}

void fillBox(Graphics &g, Rect r, int mask, int color, int pri, int ctl) {
	g.dirty = true;
	r = clipRect(r);
	for (int y = r.t; y < r.b; y++)
		for (int x = r.l; x < r.r; x++) {
			size_t o = (size_t)y * kScreenW + x;
			if (mask & 1) g.screen[o] = g.bg[o] = (uint8_t)color;
			if (mask & 2) g.pri[o] = g.bgPri[o] = (uint8_t)pri;
			if (mask & 4) g.bgCtl[o] = (uint8_t)ctl;
		}
}

// Clips a screen rectangle to the current port, as the interpreter's fill and update boxes do (scidhv 23e3:04eb).
Rect portClip(Graphics &g, Rect r) {
	const Rect &f = g.ports[g.curPort].frame;
	r.l = std::clamp(r.l, f.l, f.r); r.r = std::clamp(r.r, f.l, f.r);
	r.t = std::clamp(r.t, f.t, f.b); r.b = std::clamp(r.b, f.t, f.b);
	if (r.r < r.l) r.r = r.l;
	return r;
}

// InvertRect (scidhv 23e3:021f): a fill in pen mode 2, clipped to the port: its pen and back colours swap, others stay.
void invertBox(Graphics &g, Rect q) {
	const Port &p = g.ports[g.curPort];
	q = clipRect(portClip(g, q));
	for (int y = q.t; y < q.b; y++)
		for (int x = q.l; x < q.r; x++) {
			size_t k = (size_t)y * kScreenW + x;
			uint8_t c = g.screen[k];
			if (c == (uint8_t)p.fore) c = (uint8_t)p.back; else if (c == (uint8_t)p.back) c = (uint8_t)p.fore;
			g.screen[k] = g.bg[k] = c;
		}
	g.dirty = true;
}

// color, pri or ctl < 0 leaves that map alone.
void drawLine(Graphics &g, int x0, int y0, int x1, int y1, int color, int pri = -1, int ctl = -1) {
	g.dirty = true;
	int dx = std::abs(x1 - x0), dy = -std::abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, err = dx + dy;
	for (;;) {
		if (x0 >= 0 && y0 >= 0 && x0 < kScreenW && y0 < kScreenH) {
			size_t o = (size_t)y0 * kScreenW + x0;
			if (color >= 0) g.screen[o] = g.bg[o] = (uint8_t)color;
			if (pri >= 0) g.pri[o] = g.bgPri[o] = (uint8_t)pri;
			if (ctl >= 0) g.bgCtl[o] = (uint8_t)ctl;
		}
		if (x0 == x1 && y0 == y1) break;
		int e2 = 2 * err;
		if (e2 >= dy) { err += dy; x0 += sx; }
		if (e2 <= dx) { err += dx; y0 += sy; }
	}
}

std::string formatString(Vm &v, Graphics &g, Value *a, int argc, int &argi) {
	std::string fmt;
	if (a[0].isInt()) {   // text resource number + index
		fmt = g.text(a[0].off, argi < argc ? a[1].off : 0);
		argi = 2;
	} else { fmt = v.readString(a[0]); argi = 1; }
	return fmt;
}

// Format as the interpreter does it (scidhv 1788:11c6, 1502:003c): one flag after % ('-' left, '=' centred, none right),
// a width ('0' first fills with zeros when there is no flag), and a %s argument under 1000 is a text resource number
// followed by the string's index. Replay rules 4: it changes the text dialogs are sized from.
std::string doFormatRev4(Vm &v, Graphics &g, int argc, Value *a) {
	int ai = 0;
	const std::string fmt = formatString(v, g, a, argc, ai);
	std::string out;
	for (size_t i = 0; i < fmt.size(); i++) {
		if (fmt[i] != '%') { out += fmt[i]; continue; }
		if (++i >= fmt.size()) break;
		int just = 0;   // 0 right, 1 centre, 2 left
		if (fmt[i] == '-') { just = 2; i++; } else if (fmt[i] == '=') { just = 1; i++; }
		int width = 0;
		bool zero = false;
		if (i < fmt.size() && isdigit((unsigned char)fmt[i])) {
			zero = fmt[i] == '0' && just == 0;
			while (i < fmt.size() && isdigit((unsigned char)fmt[i])) width = width * 10 + (fmt[i++] - '0');
		}
		if (i >= fmt.size()) break;
		const char c = fmt[i];
		std::string piece;
		auto arg = [&]() { return ai < argc ? a[ai++] : Value(); };
		if (c == 'd') piece = std::to_string(arg().s());
		else if (c == 'u') piece = std::to_string(arg().off);
		else if (c == 'x') { char b[8]; snprintf(b, sizeof b, "%x", arg().off); piece = b; }
		else if (c == 'c') piece = std::string(1, (char)arg().off);
		else if (c == 's') {
			Value s = arg();
			if (s.isInt() && s.off < 1000) piece = g.text(s.off, arg().off);
			else if (!s.isInt()) piece = v.readString(s);
		} else { out += c; continue; }   // anything else (also %%) is copied
		const int len = (int)piece.size();
		if (width > len) {
			const int pad = just == 0 ? width - len : just == 1 ? (width - len) / 2 : 0;
			std::string field((size_t)width, zero ? '0' : ' ');
			field.replace((size_t)pad, (size_t)len, piece);
			piece = field;
		}
		out += piece;
	}
	return out;
}

std::string doFormat(Vm &v, Graphics &g, int argc, Value *a) {
	if (v.compatRev >= 4) return doFormatRev4(v, g, argc, a);
	int ai = 0;
	std::string fmt = formatString(v, g, a, argc, ai);
	std::string out;
	for (size_t i = 0; i < fmt.size(); i++) {
		if (fmt[i] != '%') { out += fmt[i]; continue; }
		i++;
		if (i >= fmt.size()) break;
		bool left = false, zero = false;
		int width = 0;
		for (;; i++) {
			if (fmt[i] == '-') left = true;
			else if (fmt[i] == '0' && width == 0) zero = true;
			else break;
		}
		while (i < fmt.size() && isdigit((unsigned char)fmt[i])) width = width * 10 + (fmt[i++] - '0');
		if (i < fmt.size() && fmt[i] == 'l') i++;
		if (i >= fmt.size()) break;
		std::string piece;
		char c = fmt[i];
		Value arg = ai < argc ? a[ai] : Value();
		if (c == '%') { out += '%'; continue; }
		ai++;
		if (c == 'd') piece = std::to_string(arg.s());
		else if (c == 'u') piece = std::to_string(arg.off);
		else if (c == 'x' || c == 'X') { char b[16]; snprintf(b, sizeof b, c == 'x' ? "%x" : "%X", arg.off); piece = b; }
		else if (c == 'c') piece = std::string(1, (char)arg.off);
		else if (c == 's') piece = arg.isInt() ? "" : v.readString(arg);
		while ((int)piece.size() < width) {
			if (left) piece += ' ';
			else piece.insert(piece.begin(), zero && c != 's' ? '0' : ' ');
		}
		out += piece;
	}
	return out;
}

struct Cast {
	Value obj;
	int pri, y;
	size_t order;
};

// Draws word-wrapped text; (x, y) are screen coordinates. Returns the height used.
int drawText(Graphics &G, const std::string &s, int x, int y, int maxw, int align, int fontNo, int color, int back, bool grey = false) {
	const Font *f = G.font(fontNo);
	if (!f) return 0;
	if (maxw <= 0) maxw = kScreenW;
	auto wlen = [&](const std::string &t) { return G.textWidth(t, fontNo); };
	const std::vector<std::string> lines = G.wrapText(s, maxw, fontNo);
	int ly = y;
	for (auto &ln : lines) {
		int lw = wlen(ln), lx = x;
		if (align == 1) lx = x + (maxw - lw) / 2;
		else if (align == -1) lx = x + maxw - lw;
		if (back >= 0) fillBox(G, Rect{lx, ly, lx + lw, ly + f->height}, 1, back, 0, 0);
		for (unsigned char c : ln) { G.drawChar(*f, c, lx, ly, color, grey); lx += f->charWidth(c); }
		ly += f->height;
	}
	return ly - y;
}

// The size of a text box as the interpreters measure it (scidhv 1a79:0006, SCIV256 19a8:0008): width < 0 is one line as
// wide as the text; 0 wraps at 192 and narrows to the longest line; > 0 wraps at that width and keeps it.
void textBoxSize(Graphics &g, const std::string &s, int font, int width, int &w, int &h) {
	const Font *f = g.font(font);
	const int lh = f ? f->height : 0;
	if (width < 0) { w = g.textWidth(s, font); h = lh; return; }
	const int maxw = width ? width : 192;
	const std::vector<std::string> lines = g.wrapText(s, maxw, font);
	int longest = 0;
	for (const std::string &ln : lines) longest = std::max(longest, g.textWidth(ln, font));
	w = width == 0 && longest < maxw ? longest : maxw;
	h = lh * (int)lines.size();
}

// Graph SAVE_BOX / RESTORE_BOX (and Display's save and restore pixels). Replay rules 4 save as the interpreter (scidhv
// 2439:0f66): clipped to the port, nothing (handle 0) for an empty box, and only the maps in the mask come back.
int saveBox(Graphics &g, Rect rc, int mask = 7, bool asInterpreter = false) {
	rc = clipRect(asInterpreter ? portClip(g, rc) : rc);
	if (asInterpreter && (rc.r <= rc.l || rc.b <= rc.t)) return 0;
	Graphics::Saved s;
	s.r = rc;
	s.mask = asInterpreter ? mask : 7;
	for (int y = rc.t; y < rc.b; y++) {
		size_t o = (size_t)y * kScreenW + rc.l, n = (size_t)std::max(0, rc.r - rc.l);
		auto add = [&](std::vector<uint8_t> &dst, const std::vector<uint8_t> &src) { dst.insert(dst.end(), src.begin() + o, src.begin() + o + n); };
		add(s.scr, g.screen); add(s.bgv, g.bg); add(s.pr, g.pri); add(s.bpr, g.bgPri); add(s.bct, g.bgCtl);
	}
	int h = g.nextSaved++;
	g.saved[h] = std::move(s);
	return h;
}

void restoreBox(Graphics &g, int handle) {
	auto it = g.saved.find(handle);
	if (it == g.saved.end()) return;
	Graphics::Saved &s = it->second;
	size_t n = (size_t)std::max(0, s.r.r - s.r.l), k = 0;
	for (int y = s.r.t; y < s.r.b; y++, k += n) {
		size_t o = (size_t)y * kScreenW + s.r.l;
		if (s.mask & 1) { std::memcpy(&g.screen[o], &s.scr[k], n); std::memcpy(&g.bg[o], &s.bgv[k], n); }
		if (s.mask & 2) { std::memcpy(&g.pri[o], &s.pr[k], n); std::memcpy(&g.bgPri[o], &s.bpr[k], n); }
		if (s.mask & 4) std::memcpy(&g.bgCtl[o], &s.bct[k], n);
	}
	g.saved.erase(it);
	g.dirty = true;
}

} // namespace

void registerGraphicsKernels(Vm &vm, Graphics &g) {
	Graphics *G = &g;
	// Text the game Displays on top of an animated object (the notice cards): the original draws it over the card and the
	// card is not redrawn, but we repaint every cast member each frame, so keep the text pixels and put them back on top.
	struct TextPix { size_t off; uint8_t color; };
	struct TextOver { std::vector<TextPix> px; std::vector<Value> over; };
	struct TextLayer { std::vector<TextOver> items; std::vector<Value> cast; };
	auto txt = std::make_shared<TextLayer>();
	registerMotionKernels(vm, g);
	// A transition step: the game clock runs on one tick, and a display waits for it (music and input go on meanwhile).
	G->transitionTick = [G]() {
		G->ticks++;
		if (Frontend *fe = G->frontend()) fe->waitUntil(G->ticks);
	};
	// The game's menu bar (AddMenu runs once, when the board starts, so a restored game needs it from the save).
	struct MItem { std::string text, accel; int code = 0, key = 0; bool enabled = true, sep = false; };
	struct MMenu { std::string title; std::vector<MItem> items; };
	auto menus = std::make_shared<std::vector<MMenu>>();
	// Graphics state, then (since 0.7.3) "MENU" and the menus; older saves end before it and restore without a menu bar.
	vm.addStateProvider([G, menus](std::vector<uint8_t> &out) {
		G->saveState(out);
		auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; i++) out.push_back((uint8_t)(v >> (8 * i))); };
		auto str = [&](const std::string &t) { u32((uint32_t)t.size()); out.insert(out.end(), t.begin(), t.end()); };
		out.insert(out.end(), {'M', 'E', 'N', 'U'});
		u32((uint32_t)menus->size());
		for (const MMenu &m : *menus) {
			str(m.title);
			u32((uint32_t)m.items.size());
			for (const MItem &it : m.items) { str(it.text); str(it.accel); u32((uint32_t)it.code); u32((uint32_t)it.key); u32((it.enabled ? 1u : 0u) | (it.sep ? 2u : 0u)); }
		}
	}, [G, menus](const uint8_t *&p, const uint8_t *end) {
		G->loadState(p, end);
		menus->clear();
		if (end - p < 8 || memcmp(p, "MENU", 4)) return;
		p += 4;
		bool ok = true;
		auto u32 = [&]() -> uint32_t { if (end - p < 4) { ok = false; return 0; } uint32_t v = p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); p += 4; return v; };
		auto str = [&]() { uint32_t n = u32(); if (!ok || (uint32_t)(end - p) < n) { ok = false; return std::string(); } std::string t((const char *)p, n); p += n; return t; };
		std::vector<MMenu> got;
		for (uint32_t nm = u32(); ok && got.size() < nm && nm < 64;) {
			MMenu m;
			m.title = str();
			for (uint32_t ni = u32(); ok && m.items.size() < ni && ni < 256;) {
				MItem it;
				it.text = str(); it.accel = str(); it.code = (int)u32(); it.key = (int)u32();
				const uint32_t f = u32();
				it.enabled = f & 1; it.sep = f & 2;
				m.items.push_back(std::move(it));
			}
			got.push_back(std::move(m));
		}
		if (ok) *menus = std::move(got);
	});

	// DrawPic picture [style [clear [palette]]]. Since replay rev 2, as the interpreter does: draw into the bitmaps only, keep
	// the style, mark the picture not yet shown; the next Animate shows it with the style. Older games show it at once.
	vm.setKernel("DrawPic", [G, txt](Vm &v, int argc, Value *a) {
		txt->items.clear();
		G->textOverlay.clear();
		if (v.compatRev < 2) { G->drawPic(a[0].off); G->present(); return Value(); }
		if (argc > 1) G->showStyle = a[1].s();
		G->drawPic(a[0].off);
		G->picNotValid = true;
		G->transitionPending = true;
		G->pendingPolls = 0;
		return Value();
	});
	vm.setKernel("PicNotValid", [G](Vm &, int argc, Value *a) {
		if (argc) G->picNotValid = a[0].s() != 0;
		return I(G->picNotValid ? 1 : 0);
	});
	vm.setKernel("Show", [G](Vm &, int, Value *) { G->present(); return Value(); });
	vm.setKernel("FlushResources", [G](Vm &, int, Value *) { G->flush(); return Value(); });
	vm.setKernel("Lock", [](Vm &, int, Value *) { return Value(); });   // keep a resource in memory: everything stays loaded here
	vm.setKernel("ShakeScreen", [](Vm &, int, Value *) { return Value(); });
	vm.setKernel("SetNowSeen", [](Vm &, int, Value *) { return Value(); });

	// --- view info ---
	auto cel = [G](Value *a, int argc) -> const Cel * {
		const View *v = G->view(a[0].off);
		if (!v || argc < 3) return nullptr;
		int l = a[1].s(), c = a[2].s();
		if (l < 0 || l >= (int)v->loops.size()) return nullptr;
		const Loop &lp = v->loops[l];
		if (c < 0 || c >= (int)lp.cels.size()) return nullptr;
		return &lp.cels[c];
	};
	vm.setKernel("CelWide", [cel](Vm &, int argc, Value *a) { const Cel *c = cel(a, argc); return I(c ? c->w : 0); });
	vm.setKernel("CelHigh", [cel](Vm &, int argc, Value *a) { const Cel *c = cel(a, argc); return I(c ? c->h : 0); });
	vm.setKernel("NumLoops", [G](Vm &v, int, Value *a) {
		int n = a[0].isInt() ? a[0].off : prop(v, a[0], "view");
		const View *vw = G->view(n); return I(vw ? (int)vw->loops.size() : 0);
	});
	vm.setKernel("NumCels", [G](Vm &v, int, Value *a) {
		if (a[0].isInt()) return I(0);
		const View *vw = G->view(prop(v, a[0], "view"));
		int l = prop(v, a[0], "loop");
		return I(vw && l >= 0 && l < (int)vw->loops.size() ? (int)vw->loops[l].cels.size() : 0);
	});
	vm.setKernel("DrawCel", [G, cel](Vm &, int argc, Value *a) {
		const Cel *c = cel(a, argc);
		if (!c || argc < 5) return Value();
		Port &p = G->ports[G->curPort];
		// DrawCel view loop cel x y [priority]: with a priority the cel only covers picture pixels of that priority or
		// lower (the board clock's red time wedge stays behind the hour dots).
		int priority = argc > 5 ? a[5].s() : -1;
		G->blitCel(*c, a[3].s() + p.ox, a[4].s() + p.oy, priority >= 0 && priority < 16 ? priority : -1, false, true, a[0].off);
		return Value();
	});

	// --- ports and windows ---
	vm.setKernel("GetPort", [G](Vm &, int, Value *) { return I(G->curPort); });
	vm.setKernel("SetPort", [G](Vm &, int, Value *a) {
		if (a[0].off < G->ports.size()) G->curPort = a[0].off;
		return Value();
	});
	vm.setKernel("NewWindow", [G](Vm &, int argc, Value *a) {
		Port p;
		p.frame = Rect{a[1].s(), a[0].s(), a[3].s(), a[2].s()};
		p.ox = p.frame.l; p.oy = p.frame.t;
		if (argc > 7) p.fore = a[7].s();
		if (argc > 8) p.back = a[8].s();
		G->ports.push_back(p);
		G->curPort = (int)G->ports.size() - 1;
		// type (a[5]) bit 0 = transparent: the window draws no background of its own (as the interpreter's window
		// manager). The game's BubbleWindow draws its rounded corners and outline itself and then opens as type 129
		// (user-drawn + transparent): filling the frame here painted a plain box over them.
		int type = argc > 5 ? a[5].s() : 0;
		if (p.back >= 0 && !(type & 1)) fillBox(*G, p.frame, 1, p.back, 0, 0);
		return I(G->curPort);
	});
	vm.setKernel("DisposeWindow", [G](Vm &, int, Value *a) {
		if (a[0].off > 0 && a[0].off < G->ports.size()) G->ports[a[0].off] = Port{};
		if (G->curPort == a[0].off) G->curPort = 0;
		return Value();
	});
	vm.setKernel("GlobalToLocal", [G](Vm &v, int, Value *a) {
		Port &p = G->ports[G->curPort];
		setProp(v, a[0], "x", prop(v, a[0], "x") - p.ox); setProp(v, a[0], "y", prop(v, a[0], "y") - p.oy);
		return a[0];
	});
	vm.setKernel("LocalToGlobal", [G](Vm &v, int, Value *a) {
		Port &p = G->ports[G->curPort];
		setProp(v, a[0], "x", prop(v, a[0], "x") + p.ox); setProp(v, a[0], "y", prop(v, a[0], "y") + p.oy);
		return a[0];
	});

	// --- Graph ---
	vm.setKernel("Graph", [G](Vm &v, int argc, Value *a) {
		if (argc < 1) return Value();
		Port &p = G->ports[G->curPort];
		Value *r = a + 1;
		switch (a[0].s()) {
		case 2: return I(256);
		case 4: {   // DRAW_LINE y1 x1 y2 x2 color priority control: -1 (any value whose low byte is 255) skips that map
			auto arg = [&](int k) { int v = argc > k + 1 ? r[k].s() : -1; return (v & 0xff) == 0xff ? -1 : v & 0xff; };
			const int pri = arg(5);
			drawLine(*G, r[1].s() + p.ox, r[0].s() + p.oy, r[3].s() + p.ox, r[2].s() + p.oy, arg(4), pri < 0 ? -1 : pri & 15, arg(6) < 0 ? -1 : arg(6) & 15);
			break;
		}
		case 7: return I(saveBox(*G, portRect(*G, r), argc > 5 ? r[4].s() : 7, v.compatRev >= 4));   // save box: top left bottom right mapMask
		case 8: restoreBox(*G, r[0].off); break;
		case 9: fillBox(*G, portClip(*G, portRect(*G, r)), 1, p.back, 0, 0); break;
		case 10: fillBox(*G, portClip(*G, portRect(*G, r)), 1, p.fore, 0, 0); break;
		case 11: fillBox(*G, portClip(*G, portRect(*G, r)), r[4].s(), r[5].s(), argc > 7 ? r[6].s() : 0, argc > 8 ? r[7].s() : 0); break;
		case 12: case 13: G->present(); break;
		default: break;
		}
		return Value();
	});

	vm.setKernel("Palette", [G](Vm &v, int argc, Value *a) {
		if (argc >= 3 && a[0].s() == 3) {   // palUNSET_FLAG start end: release those entries for views to take (end not included, as the interpreter)
			bool freed = false;
			for (int i = std::max(0, (int)a[1].s()); i < std::min(256, (int)a[2].s()); i++) { freed |= G->pal.used[i]; G->pal.used[i] = false; }
			if (freed) G->palGeneration++;   // views drawn from now on may claim the released entries
			return Value();
		}
		if (argc && a[0].s() == 5 /* find color */ && argc >= 4) {
			if (v.compatRev >= 6) {   // replay rules 6, as the interpreter: entries in use, |dr|+|dg|+|db|, the last of equal ones; none: 256
				int best = 256, bd = 0xffff;
				for (int i = 0; i < 256; i++) {
					if (!G->pal.used[i]) continue;
					const int d = std::abs(G->pal.r[i] - (a[1].s() & 0xff)) + std::abs(G->pal.g[i] - (a[2].s() & 0xff)) + std::abs(G->pal.b[i] - (a[3].s() & 0xff));
					if (d <= bd) { bd = d; best = i; }
				}
				return I(best);
			}
			int best = 0, bd = 1 << 30;
			for (int i = 0; i < 256; i++) {
				int dr = G->pal.r[i] - a[1].s(), dg = G->pal.g[i] - a[2].s(), db = G->pal.b[i] - a[3].s();
				int d = dr * dr + dg * dg + db * db;
				if (d < bd) { bd = d; best = i; }
			}
			return I(best);
		}
		return Value();
	});

	// --- text ---
	vm.setKernel("Format", [G](Vm &v, int argc, Value *a) {
		std::string s = doFormat(v, *G, argc - 1, a + 1);
		v.writeString(a[0], s);
		return a[0];
	});
	vm.setKernel("GetFarText", [G](Vm &v, int, Value *a) {
		v.writeString(a[2], G->text(a[0].off, a[1].off));
		return a[2];
	});
	vm.setKernel("TextSize", [G](Vm &v, int argc, Value *a) {
		if (v.compatRev >= 3) {   // replay rules 3: the interpreter's sizes (dialog items are laid out from them)
			const std::string s = a[1].isInt() ? "" : v.readString(a[1]);
			int font = argc > 2 ? a[2].s() : -1;
			if (font == -1) font = G->ports[G->curPort].font;
			int w = 0, h = 0;
			textBoxSize(*G, s, font, argc > 3 ? a[3].s() : 0, w, h);
			if (Value *r = v.cell(a[0])) { r[0] = I(0); r[1] = I(0); r[2] = I(h); r[3] = I(w); }
			return Value();
		}
		std::string s = a[1].isInt() ? "" : v.readString(a[1]);
		int font = argc > 2 ? a[2].s() : 0, maxw = argc > 3 ? a[3].s() : 0;
		const Font *f = G->font(font);
		int lh = f ? f->height : 8, lines = 1, w = 0, cur = 0;
		if (maxw <= 0) maxw = kScreenW;
		std::string word;
		auto flush = [&]() {
			int ww = G->textWidth(word, font);
			if (cur + ww > maxw && cur > 0) { lines++; w = std::max(w, cur); cur = 0; }
			cur += ww; word.clear();
		};
		for (char ch : s) {
			if (ch == '\n') { flush(); w = std::max(w, cur); cur = 0; lines++; }
			else if (ch == ' ') { word += ch; flush(); }
			else word += ch;
		}
		flush(); w = std::max(w, cur);
		if (Value *r = v.cell(a[0])) { r[0] = I(0); r[1] = I(0); r[2] = I(lines * lh); r[3] = I(w); }
		return Value();
	});
	// Display text [options]: as scidhv 1788:0414. Colour 0, the port's font, no background, one line (dsWIDTH wraps);
	// dsCOORD moves the port's pen and the pen stays there; a box that would run off the 320x200 screen moves the pen
	// back onto it. The background fills the whole box. Every other port setting comes back afterwards.
	vm.setKernel("Display", [G, txt](Vm &v, int argc, Value *a) {
		int i = 0;
		std::string s;
		if (a[0].isInt()) { s = G->text(a[0].off, argc > 1 ? a[1].off : 0); i = 2; }
		else { s = v.readString(a[0]); i = 1; }
		Port &p = G->ports[G->curPort];
		int color = 0, back = -1, font = p.font, width = -1, align = 0;
		bool save = false, grey = false;
		for (; i < argc; i++) {
			switch (a[i].s()) {
			case 100: p.penX = a[i + 1].s(); p.penY = a[i + 2].s(); i += 2; break;
			case 101: align = a[++i].s(); break;
			case 102: color = a[++i].s(); break;
			case 103: back = a[++i].s(); break;
			case 104: grey = a[++i].s() != 0; break;   // dsGRAY: the text dithered, as a disabled item
			case 105: { const int f = a[++i].s(); if (G->font(f)) font = f; break; }   // a font that won't load: the port's stays
			case 106: width = a[++i].s(); break;
			case 107: save = true; break;   // dsSAVEPIXELS: the saved box is the result
			case 108: if (i + 1 < argc) restoreBox(*G, a[i + 1].off); return Value();   // dsRESTOREPIXELS handle
			default: break;
			}
		}
		int w = 0, h = 0;
		textBoxSize(*G, s, font, width, w, h);
		if (p.penY + h > 200) p.penY = 200 - h;
		if (p.penX + w > 320) p.penX = 320 - w;
		const int x = p.penX, y = p.penY;
		const Rect box{x + p.ox, y + p.oy, x + w + p.ox, y + h + p.oy};
		Value result;
		if (save) result = I(saveBox(*G, box, 1, v.compatRev >= 4));
		std::vector<uint8_t> before;
		if (!txt->cast.empty()) before = G->bg;
		if (back != -1) fillBox(*G, portClip(*G, box), 1, back, 0, 0);
		drawText(*G, s, box.l, box.t, w, align, font, color, -1, grey);
		if (!before.empty()) {
			// Which animated objects does the text sit on?
			int tl = x + p.ox, tt = y + p.oy, tb = y + p.oy + std::max(h, 1);
			TextOver it;
			for (Value o : txt->cast) {
				if (!v.objectAt(o)) continue;
				int l = prop(v, o, "nsLeft"), t = prop(v, o, "nsTop"), r = prop(v, o, "nsRight"), b = prop(v, o, "nsBottom");
				int vn = prop(v, o, "view");
				// only the notice cards (rent due, wages, ...) and the win scene's pedestal ("WINNER", view 609): other
				// text is drawn by windows that restore their own pixels
				if ((vn < 310 || vn > 330) && vn != 609) continue;
				// starts on the card: the doctor's bill amount (y 135, font 4 is 9 high) runs one pixel past its bottom
				const bool inside = tl >= l && tl < r && tt >= t && tt < b;
				const bool onPedestal = vn == 609 && tl < r && tl + w > l && tt < b && tb > t;   // "WINNER" hangs below the pedestal's edge
				if (r > l && b > t && (inside || onPedestal)) it.over.push_back(o);
			}
			if (!it.over.empty()) {
				LOGI("card text: view %d \"%s\" at %d,%d", prop(v, it.over.front(), "view"), s.c_str(), x, y);
				for (size_t k = 0; k < G->bg.size(); k++)
					if (G->bg[k] != before[k]) { it.px.push_back({k, G->bg[k]}); G->bg[k] = before[k]; }   // on screen and in the overlay, not baked into the picture
				txt->items.push_back(std::move(it));
			}
		}
		return result;
	});

	// --- dialog controls (type: 1 button, 2 text, 3 edit, 4 icon, 6/7 selector), as scidhv 162d:0708 draws them ---
	// Rectangles shrink and grow by one pixel the way the interpreter's InsetRect calls do; erase = the port's back colour,
	// frame = one-pixel lines in its pen colour, both clipped to the port. state: 1 enabled (else grey text), 8 selected
	// (a second frame, or the edit cursor), 0x20 framed icon.
	// The floppy interpreter (SCIV256 14f9:0391, run with the floppy scripts) draws icons a little differently: at the
	// icon's priority, no 0x20 frame, and framed like the other controls when selected.
	const bool floppyControls = vm.resources().layout() == "6/26";
	vm.setKernel("DrawControl", [G, floppyControls](Vm &v, int, Value *a) {
		Value o = a[0];
		Port &p = G->ports[G->curPort];
		const int type = prop(v, o, "type"), state = prop(v, o, "state");
		Rect r{prop(v, o, "nsLeft") + p.ox, prop(v, o, "nsTop") + p.oy, prop(v, o, "nsRight") + p.ox, prop(v, o, "nsBottom") + p.oy};
		auto inset = [](Rect &q, int dx, int dy) { q.l += dx; q.r -= dx; q.t += dy; q.b -= dy; };
		auto erase = [&](Rect q) { fillBox(*G, portClip(*G, q), 1, p.back, 0, 0); };
		auto frame = [&](Rect q) {
			for (Rect e : {Rect{q.l, q.t, q.r, q.t + 1}, Rect{q.l, q.b - 1, q.r, q.b}, Rect{q.l, q.t, q.l + 1, q.b}, Rect{q.r - 1, q.t, q.r, q.b}})
				fillBox(*G, portClip(*G, e), 1, p.fore, 0, 0);
		};
		auto invert = [&](Rect q) { invertBox(*G, q); };
		auto text = [&]() { return v.readString(v.send(o, "text")); };
		const int fontSel = v.selectorId("font");
		const int font = fontSel >= 0 && v.respondsTo(o, (uint16_t)fontSel) ? prop(v, o, "font") : p.font;
		auto textBox = [&](const std::string &t, Rect q, int mode, int fnt, bool grey = false) {
			drawText(*G, t, q.l, q.t, q.r - q.l, mode, fnt, p.fore, -1, grey);
		};
		switch (type) {
		case 1:   // button: erased and framed one pixel outside, text centred one pixel inside, grey when disabled
			inset(r, -1, -1); erase(r); frame(r);
			inset(r, 2, 2); textBox(text(), r, 1, font, !(state & 1));
			inset(r, -1, -1);
			break;
		case 2:   // text
			inset(r, -1, -1); erase(r);
			inset(r, 1, 1); textBox(text(), r, (int16_t)prop(v, o, "mode"), font);
			break;
		case 3: {   // edit: erased inside, framed outside, text from the corner; the cursor is drawn when selected
			erase(r);
			inset(r, -1, -1); frame(r);
			inset(r, 1, 1);
			const std::string t = text();
			textBox(t, r, 0, font);
			if (state & 8) {
				const Font *f = G->font(font);
				int cur = std::clamp<int>(prop(v, o, "cursor"), 0, (int)t.size());
				if (f) {
					int x = r.l + G->textWidth(t.substr(0, cur), font);
					invert(Rect{x, r.t, x + (cur < (int)t.size() ? f->charWidth((unsigned char)t[cur]) : 1), r.t + f->height});
				}
			}
			return Value();
		}
		case 4: {   // icon, framed when state 0x20 (floppy: at its priority, and framed when selected, below)
			int pri = -1;
			if (floppyControls) { const int sel = v.selectorId("priority"); pri = sel >= 0 && v.respondsTo(o, (uint16_t)sel) ? prop(v, o, "priority") : 0; }
			if (const View *vw = G->view(prop(v, o, "view"))) {
				int l = prop(v, o, "loop"), c = prop(v, o, "cel");
				if (l >= 0 && l < (int)vw->loops.size() && c >= 0 && c < (int)vw->loops[l].cels.size())
					G->blitCel(vw->loops[l].cels[c], r.l, r.t, pri, false, true, prop(v, o, "view"));
			}
			if (floppyControls) break;
			if (state & 0x20) frame(r);
			return Value();
		}
		case 6: case 7: {   // selector list (scidhv 162d:0a62): up/down arrows in font 0, x chars per line, y lines
			erase(r);
			inset(r, -1, -1); frame(r);
			const Rect grown = r;   // selected (type 7): the interpreter frames this, the list's own outline
			textBox("\x18", r, 1, 0);
			textBox("\x19", Rect{r.l, r.b - 10, r.r, r.b}, 1, 0);
			inset(r, 0, 10); frame(r);
			inset(r, 1, 1);
			const Font *f = G->font(font);
			const int lh = f ? f->height : 0, cols = prop(v, o, "x"), rows = prop(v, o, "y");
			Value str = v.send(o, "topString");   // the first line shown (scrolling moves it), not the start of the text
			if (str.isZero()) str = v.send(o, "text");
			const Value cursor = v.send(o, "cursor");
			Rect ln{r.l, r.t, r.r, r.t + lh};
			for (int i = 0; i < rows; i++) {
				erase(ln);
				if (f && !str.isInt() && v.getByte(str, 0)) {
					std::string s = v.readString(str);
					if ((int)s.size() > cols) s.resize(std::max(0, cols));
					int x = ln.l;
					for (unsigned char c : s) { G->drawChar(*f, c, x, ln.t, p.fore); x += f->charWidth(c); }
					if (cursor == str && type != 7) invert(ln);
					str.off = (uint16_t)(str.off + cols);
				}
				ln.t += lh; ln.b += lh;
			}
			if ((state & 8) && type == 7) frame(grown);
			return Value();
		}
		default: return Value();
		}
		if ((state & 8) && type != 6) frame(r);   // selected (edit, icon and type 6 excepted)
		return Value();
	});
	// HiliteControl (scidhv 162d:06b0): types 1-5 invert their rectangle; called twice it puts the pixels back.
	vm.setKernel("HiliteControl", [G](Vm &v, int, Value *a) {
		Value o = a[0];
		const Port &p = G->ports[G->curPort];
		const int type = prop(v, o, "type");
		if (type > 0 && type < 6)
			invertBox(*G, Rect{prop(v, o, "nsLeft") + p.ox, prop(v, o, "nsTop") + p.oy, prop(v, o, "nsRight") + p.ox, prop(v, o, "nsBottom") + p.oy});
		return Value();
	});
	// --- the game's menu bar (AddMenu / SetMenu / GetMenu / MenuSelect) ---
	// Shown only while it is used: Esc, a click on the top 10 rows, or a menu shortcut key (F-keys, Ctrl-letters).
	vm.setKernel("DrawMenuBar", [](Vm &, int, Value *) { return Value(); });
	vm.setKernel("AddMenu", [menus](Vm &v, int argc, Value *a) {
		if (argc < 2) return Value();
		MMenu m;
		m.title = v.readString(a[0]);
		std::string spec = v.readString(a[1]);
		int idx = (int)menus->size() + 1, n = 0;
		size_t pos = 0;
		while (pos <= spec.size()) {
			size_t e = spec.find(':', pos);
			if (e == std::string::npos) e = spec.size();
			std::string it = spec.substr(pos, e - pos);
			pos = e + 1;
			MItem mi;
			mi.code = (idx << 8) | ++n;
			size_t bt = it.find('`');
			std::string key = bt == std::string::npos ? "" : it.substr(bt + 1);
			if (bt != std::string::npos) it = it.substr(0, bt);
			while (!it.empty() && it.back() == ' ') it.pop_back();
			if (it.rfind("--", 0) == 0) { mi.sep = true; mi.enabled = false; }
			else {
				mi.text = it;
				if (key.size() >= 2 && key[0] == '#') { int d = key[1] - '0'; int f = d == 0 ? 10 : d; mi.key = 0x3b00 + (f - 1) * 0x100; mi.accel = "F" + std::to_string(f); }
				else if (key.size() >= 2 && key[0] == '^') { int c = toupper((unsigned char)key[1]); mi.key = c - 'A' + 1; mi.accel = std::string("^") + (char)c; }
			}
			m.items.push_back(mi);
			if (e >= spec.size()) break;
		}
		menus->push_back(std::move(m));
		return Value();
	});
	auto findItem = [menus](int code) -> MItem * {
		int mi = (code >> 8) - 1, it = (code & 255) - 1;
		if (mi < 0 || mi >= (int)menus->size() || it < 0 || it >= (int)(*menus)[mi].items.size()) return nullptr;
		return &(*menus)[mi].items[it];
	};
	vm.setKernel("SetMenu", [findItem](Vm &v, int argc, Value *a) {
		if (argc < 3) return Value();
		MItem *m = findItem(a[0].s());
		if (!m || m->sep) return Value();
		int p = a[1].s();
		if (p == 112) m->enabled = a[2].s() != 0;
		else if (p == 110) m->text = v.readString(a[2]);
		return Value();
	});
	vm.setKernel("GetMenu", [findItem](Vm &, int argc, Value *a) {
		if (argc < 2) return I(0);
		MItem *m = findItem(a[0].s());
		return I(m && a[1].s() == 112 ? (m->enabled ? 1 : 0) : 0);
	});
	auto armed = std::make_shared<bool>(true);   // the top-edge hover opens the bar again only after the pointer has left the edge
	vm.setKernel("MenuSelect", [G, menus, armed, findItem](Vm &v, int argc, Value *a) {
		if (argc < 1 || !G->menuBar || menus->empty() || !v.objectAt(a[0])) return I(0);
		const bool host = (bool)G->barAction;   // online: host screens only
		if (host && G->removalTurn && G->removalTurn()) {   // ... but in the turn that takes a forfeited player out, the game's
			Value ev = a[0];                                  // own Ctrl-Z does it: a key in the log, so every client replays it
			MItem *del = findItem(769);
			if (!prop(v, ev, "claimed") && (prop(v, ev, "type") & 4) && prop(v, ev, "message") == 26 && del && del->enabled) {
				setProp(v, ev, "claimed", 1);
				return I(769);
			}
		}
		if (host && !(G->barAllowed && G->barAllowed())) return I(0);
		Value ev = a[0];
		if (prop(v, ev, "claimed")) return I(0);
		int type = prop(v, ev, "type"), msg = prop(v, ev, "message"), my = prop(v, ev, "y"), mx = prop(v, ev, "x");
		std::vector<MMenu> all = *menus;
		if (G->hostMenu) { MMenu h; h.title = " Settings "; MItem it; it.text = "Sound, display, online ..."; it.code = 0xff01; h.items.push_back(it); all.push_back(h); }
		if (host) for (auto &m : all) for (auto &it : m.items) it.enabled = it.code == 257 || it.code == 258 || it.code == 773 || it.code == 1025 || it.code == 1026;   // About, Help, Volume, Statistics, Goals
		const Font *f = G->font(0);
		if (!f) return I(0);
		int startMenu = -1;
		bool byMouse = false, hover = false;
		if (host && (type & 4)) return I(0);   // no shortcut keys online: the game's own key handling stays as it was
		if (type & 4) {
			if (msg == 27) startMenu = 0;
			else for (auto &m : all) for (auto &it : m.items)
				if (it.key && it.key == msg && it.enabled) { setProp(v, ev, "claimed", 1); return I(it.code); }
		} else if ((type & 1) && my < 10 && !(prop(v, ev, "modifiers") & 3)) { startMenu = -2; byMouse = true; }
		else if (type == 0 && my <= 1 && *armed) { startMenu = -2; byMouse = true; hover = true; }   // the pointer reached the top edge
		if (type == 0 && my > 1) *armed = true;
		if (startMenu == -1) return I(0);
		setProp(v, ev, "claimed", 1);

		// layout
		auto tw = [&](const std::string &t) { return G->textWidth(t, 0); };
		auto title = [&](const MMenu &m) { std::string t = m.title; for (char &c : t) if (c == 1) c = '*'; return t; };
		std::vector<int> tx(all.size()), ddW(all.size(), 0);
		int x = 0;
		for (size_t i = 0; i < all.size(); i++) {
			tx[i] = x; x += tw(title(all[i]));
			int w = 0;
			for (auto &it : all[i].items) w = std::max(w, tw(it.text) + (it.accel.empty() ? 0 : tw(it.accel) + 14));
			ddW[i] = w + 12;
		}
		const int rowH = f->height + 2, sepH = 5;
		auto rowTop = [&](const MMenu &m, int row) { int y = 12; for (int i = 0; i < row; i++) y += m.items[i].sep ? sepH : rowH; return y; };
		auto menuAt = [&](int px) { for (int i = (int)all.size() - 1; i >= 0; i--) if (px >= tx[i]) return i; return 0; };
		auto itemAt = [&](int mi, int px, int py) {
			int l = std::min(tx[mi], kScreenW - ddW[mi]);
			if (px < l || px >= l + ddW[mi]) return -1;
			for (size_t i = 0; i < all[mi].items.size(); i++) { int t = rowTop(all[mi], (int)i); if (py >= t && py < t + (all[mi].items[i].sep ? sepH : rowH)) return (int)i; }
			return -1;
		};
		auto firstEnabled = [&](int mi, int from, int dir) {
			int n = (int)all[mi].items.size();
			for (int k = 0; k < n; k++) { int i = ((from + dir * k) % n + n) % n; if (all[mi].items[i].enabled) return i; }
			return -1;
		};

		std::vector<uint8_t> base = G->screen;
		std::vector<uint8_t> frame;
		auto put = [&](int px, int py, uint8_t c) { if (px >= 0 && py >= 0 && px < kScreenW && py < kScreenH) frame[(size_t)py * kScreenW + px] = c; };
		auto box = [&](int l, int t, int r, int b, uint8_t c) { for (int yy = t; yy < b; yy++) for (int xx = l; xx < r; xx++) put(xx, yy, c); };
		auto text = [&](const std::string &s, int px, int py, uint8_t c, bool dim) {
			for (unsigned char ch : s) {
				int idx = ch - f->first;
				if (idx >= 0 && idx < (int)f->chars.size()) {
					const FontChar &fc = f->chars[idx];
					for (int j = 0; j < fc.h; j++) for (int i = 0; i < fc.w; i++)
						if ((fc.rows[(size_t)j * fc.stride + i / 8] & (0x80 >> (i % 8))) && !(dim && ((i + j) & 1))) put(px + i, py + j, c);
				}
				px += f->charWidth(ch);
			}
		};
		int cur = startMenu, item = -1;
		Frontend *fe = G->frontend();
		if (!fe) return I(0);
		if (byMouse) { cur = menuAt(mx); item = -1; }
		else item = firstEnabled(cur, 0, 1);
		int result = 0;
		int lastMx = -1, lastMy = -1;
		fe->escToGame(true);
		struct SoundHold { Graphics *g; bool on; ~SoundHold() { if (on) g->soundHold(false); } } soundHold{G, host && G->soundHold != nullptr};
		if (soundHold.on) G->soundHold(true);   // online the bar holds the game's clock: no note left hanging
		bool done = false;
		while (!done) {
			fe->pump();
			InputEvent e;
			while (!done && (host ? fe->pollRaw(e) : fe->pollEvent(e))) {
				if (e.type & 4) {
					if (e.message == 27) done = true;
					else if (e.message == 13) { if (item >= 0 && all[cur].items[item].enabled) { result = all[cur].items[item].code; done = true; } }
					else if (e.message == 0x5000) item = firstEnabled(cur, item < 0 ? 0 : item + 1, 1);
					else if (e.message == 0x4800) item = firstEnabled(cur, item < 0 ? -1 : item - 1, -1);
					else if (e.message == 0x4d00) { cur = (cur + 1) % (int)all.size(); item = firstEnabled(cur, 0, 1); }
					else if (e.message == 0x4b00) { cur = (cur + (int)all.size() - 1) % (int)all.size(); item = firstEnabled(cur, 0, 1); }
				} else if (e.type & 1) {
					if (e.y < 10) { cur = menuAt(e.x); item = -1; }
					else if (itemAt(cur, e.x, e.y) < 0) done = true;   // click outside everything closes the menu
					else { int it = itemAt(cur, e.x, e.y); if (all[cur].items[it].enabled) { result = all[cur].items[it].code; done = true; } }
				} else if (e.type & 2) {
					int it = e.y >= 10 ? itemAt(cur, e.x, e.y) : -1;
					if (it >= 0 && all[cur].items[it].enabled) { result = all[cur].items[it].code; done = true; }
					else if (e.y >= 10 && byMouse) done = true;
				}
			}
			int px, py;
			if (fe->mousePos(px, py) && (px != lastMx || py != lastMy)) {
				lastMx = px; lastMy = py; G->cursorX = px; G->cursorY = py;
				if (hover && py >= 10 && itemAt(cur, px, py) < 0) { done = true; break; }   // opened by hovering: moving away closes it
				if (py < 10) { int m = menuAt(px); if (m != cur) { cur = m; item = -1; } }
				else { int it = itemAt(cur, px, py); if (it >= 0 && all[cur].items[it].enabled) item = it; else if (it < 0) item = -1; }
			}
			if (done) break;
			frame = base;
			box(0, 0, kScreenW, 10, 255);
			box(0, 10, kScreenW, 11, 0);
			for (size_t i = 0; i < all.size(); i++) {
				int w = tw(title(all[i]));
				if ((int)i == cur) { box(tx[i], 0, tx[i] + w, 10, 0); text(title(all[i]), tx[i], 1, 255, false); }
				else text(title(all[i]), tx[i], 1, 0, false);
			}
			{
				const MMenu &m = all[cur];
				int l = std::min(tx[cur], kScreenW - ddW[cur]);
				int h = rowTop(m, (int)m.items.size()) - 11 + 1;
				box(l - 1, 10, l + ddW[cur] + 1, 11 + h, 0);
				box(l, 11, l + ddW[cur], 11 + h - 1, 255);
				for (size_t i = 0; i < m.items.size(); i++) {
					int t = rowTop(m, (int)i);
					const MItem &it = m.items[i];
					if (it.sep) { for (int xx = l + 2; xx < l + ddW[cur] - 2; xx++) put(xx, t + 2, 0); continue; }
					bool sel = (int)i == item;
					if (sel) box(l, t, l + ddW[cur], t + rowH, 0);
					uint8_t c = sel ? 255 : 0;
					text(it.text, l + 6, t + 1, c, !it.enabled);
					if (!it.accel.empty()) text(it.accel, l + ddW[cur] - 6 - tw(it.accel), t + 1, c, !it.enabled);
				}
			}
			G->screen = frame;
			G->dirty = true;
			G->present();
			if (host) std::this_thread::sleep_for(std::chrono::milliseconds(16));   // the game's clock must not move: a replay has no menu
			else { G->ticks++; fe->waitUntil(G->ticks); }
		}
		fe->escToGame(false);
		*armed = false;
		G->screen = base;
		G->dirty = true;
		G->present();
		G->hasPending = false;
		if (result == 0xff01) { if (G->hostMenu) G->hostMenu(); return I(0); }
		if (host) { if (result) G->barAction(result); return I(0); }
		return I(result);
	});
	// FileIO: the game's own files (config, directory, saves) live in ./saves, one flat folder, names lower-cased.
	{
		struct Files { std::map<int, FILE *> open; int next = 1; std::vector<std::string> found; size_t foundAt = 0; };
		auto F = std::make_shared<Files>();
		auto path = [](const std::string &name) {
			std::string n;
			for (char c : name) { if (c == '/' || c == '\\' || c == ':') n.clear(); else n += (char)tolower((unsigned char)c); }
			return std::string("saves/") + n;
		};
		vm.setKernel("FileIO", [F, path](Vm &v, int argc, Value *a) -> Value {
			if (argc < 1) return Value();
			#ifdef _WIN32
			mkdir("saves");
#else
			mkdir("saves", 0777);
#endif
			switch (a[0].s()) {
			case 0: {   // open(name, mode): 0 open-or-create, 1 open-or-fail, 2 create/truncate
				if (argc < 3) return I(-1);
				std::string p = path(v.readString(a[1]));
				int mode = a[2].s();
				FILE *f = nullptr;
				if (mode == 2) f = fopen(p.c_str(), "w+b");
				else { f = fopen(p.c_str(), "r+b"); if (!f && mode == 0) f = fopen(p.c_str(), "w+b"); if (!f && mode == 1) f = fopen(p.c_str(), "rb"); }
				if (!f) return I(-1);
				int h = F->next++;
				F->open[h] = f;
				return I(h);
			}
			case 1: { auto it = F->open.find(argc > 1 ? a[1].s() : -1); if (it != F->open.end()) { fclose(it->second); F->open.erase(it); } return Value(); }
			case 2: {   // readRaw(handle, buf, size)
				auto it = F->open.find(a[1].s());
				if (it == F->open.end() || argc < 4) return I(0);
				int n = a[3].s(), got = 0;
				for (; got < n; got++) { int c = fgetc(it->second); if (c == EOF) break; v.setByte(a[2], got, c); }
				return I(got);
			}
			case 3: {   // writeRaw(handle, buf, size)
				auto it = F->open.find(a[1].s());
				if (it == F->open.end() || argc < 4) return I(0);
				int n = a[3].s();
				for (int i = 0; i < n; i++) fputc(v.getByte(a[2], i), it->second);
				return I(n);
			}
			case 4: remove(path(v.readString(a[1])).c_str()); return Value();
			case 5: {   // readString(buf, size, handle)
				if (argc < 4) return I(0);
				auto it = F->open.find(a[3].s());
				if (it == F->open.end()) return I(0);
				std::string line;
				int max = a[2].s();
				for (int c; (int)line.size() < max - 1 && (c = fgetc(it->second)) != EOF;) { line += (char)c; if (c == '\n') break; }
				if (line.empty()) return I(0);
				v.writeString(a[1], line);
				return a[1];
			}
			case 6: {   // writeString(handle, str)
				auto it = F->open.find(a[1].s());
				if (it == F->open.end() || argc < 3) return I(0);
				std::string t = v.readString(a[2]);
				fwrite(t.data(), 1, t.size(), it->second);
				return I(0);
			}
			case 7: {   // seek(handle, offset, whence)
				auto it = F->open.find(a[1].s());
				if (it == F->open.end() || argc < 4) return I(-1);
				return I(fseek(it->second, a[2].s(), a[3].s() == 0 ? SEEK_SET : a[3].s() == 1 ? SEEK_CUR : SEEK_END));
			}
			case 8: case 9: {   // findFirst(spec, buf, attr) / findNext(buf)
				if (a[0].s() == 8) {
					F->found.clear(); F->foundAt = 0;
					std::string spec = v.readString(a[1]);
					std::string pat = path(spec).substr(6);
					DIR *d = opendir("saves");
					while (d) {
						dirent *e = readdir(d);
						if (!e) break;
						std::string n = e->d_name;
						if (n == "." || n == "..") continue;
						// match "*.ext" / "name.*" style patterns
						size_t star = pat.find('*');
						bool ok = star == std::string::npos ? n == pat : (n.size() >= pat.size() - 1 && n.compare(0, star, pat, 0, star) == 0 && n.compare(n.size() - (pat.size() - star - 1), std::string::npos, pat, star + 1, std::string::npos) == 0);
						if (ok) F->found.push_back(n);
					}
					if (d) closedir(d);
				}
				Value buf = a[a[0].s() == 8 ? 2 : 1];
				if (F->foundAt >= F->found.size()) return I(0);
				v.writeString(buf, F->found[F->foundAt++]);
				return buf;
			}
			case 10: { FILE *f = fopen(path(v.readString(a[1])).c_str(), "rb"); if (f) { fclose(f); return I(1); } return I(0); }
			default: return Value();
			}
		});
	}

	// --- cursor, input, time ---
	vm.setKernel("SetCursor", [G](Vm &, int argc, Value *a) {
		if (argc == 1) { G->cursorVisible = a[0].s() != 0; G->dirty = true; return Value(); }
		auto warp = [G]() { if (Frontend *fe = G->frontend()) fe->warpMouse(G->cursorX, G->cursorY); };
		if (argc == 2 && a[0].off < 900 && a[1].off < 900) { G->cursorX = a[0].s(); G->cursorY = a[1].s(); warp(); G->dirty = true; return Value(); }
		if (argc >= 1) G->setCursor(a[0].off);
		if (argc >= 2) G->cursorVisible = a[1].s() != 0;
		if (argc >= 4) { G->cursorX = a[2].s(); G->cursorY = a[3].s(); warp(); }
		G->dirty = true;
		return Value();
	});
	vm.setKernel("GetEvent", [G](Vm &v, int, Value *a) {
		// mask bit 0x8000 = peek (leave the event queued); events outside the mask stay queued.
		Frontend *fe = G->frontend();
		int mask = a[0].off & 0x7fff;
		bool peek = a[0].off & 0x8000;
		if (fe) fe->pump();
		if (G->frameHook) G->frameHook(v);
		if (!peek && G->waitHook) G->waitHook(v);   // sub-screens poll for events without calling Wait
		if (G->needsRedraw && G->needsRedraw()) G->dirty = true;
		if (G->caption && G->caption().key() != G->captionShown) G->dirty = true;   // a caption came or went on a still screen
		// A new picture still waiting for an Animate when the game is polling for input: show it now.
		if (G->transitionPending && ++G->pendingPolls >= 3) { G->runTransition(); G->picNotValid = false; }
		if (!G->hasPending && fe && fe->pollEvent(G->pending)) G->hasPending = true;
		int mx, my;
		if (fe && fe->mousePos(mx, my) && (mx != G->cursorX || my != G->cursorY)) { G->cursorX = mx; G->cursorY = my; G->dirty = true; }
		InputEvent e;
		bool got = G->hasPending && (G->pending.type & mask);
		if (got && G->eventFilter && !G->eventFilter(v, G->pending)) { if (!peek) G->hasPending = false; got = false; }   // vetoed by a house rule
		if (got) {
			e = G->pending;
			if (!peek) G->hasPending = false;
		} else {
			G->ticks++;
			if (fe) fe->waitUntil(G->ticks);
		}
		if (G->dirty) G->present();
		if (e.type) { G->cursorX = e.x; G->cursorY = e.y; }
		setProp(v, a[1], "type", e.type);
		setProp(v, a[1], "message", e.message);
		setProp(v, a[1], "modifiers", e.modifiers);
		setProp(v, a[1], "x", G->cursorX);
		setProp(v, a[1], "y", G->cursorY);
		setProp(v, a[1], "claimed", 0);
		return I(e.type);
	});
	vm.setKernel("Wait", [G](Vm &v, int, Value *a) {
		if (G->frameHook) G->frameHook(v);
		if (G->waitHook) G->waitHook(v);
		// A game running at speed 0 (the start-up speed test) should look like a fast machine:
		// let the virtual clock advance one tick per three zero-length waits.
		if (a[0].s() == 0 && ++G->zeroWaits % 3 == 0) G->ticks++;
		int target = G->lastWait + a[0].s();
		int delta = std::max(0, G->ticks - G->lastWait);
		if (target > G->ticks) G->ticks = target;
		if (Frontend *fe = G->frontend()) fe->waitUntil(G->ticks);
		G->lastWait = G->ticks;
		return I(delta);
	});
	vm.setKernel("GetTime", [G](Vm &, int argc, Value *a) {
		int mode = argc ? a[0].s() : 0;
		if (mode == 0) return I(G->ticks & 0xffff);
		if (!G->timeBase) G->timeBase = (long long)std::time(nullptr);   // wall clock at start; afterwards the virtual clock drives it
		std::time_t t = (std::time_t)G->timeBase + G->ticks / 60;
		std::tm tm = *std::localtime(&t);
		if (mode == 1) return I((tm.tm_hour << 11) | (tm.tm_min << 5) | (tm.tm_sec / 2));
		return I(((tm.tm_year + 1900 - 1980) << 9) | ((tm.tm_mon + 1) << 5) | tm.tm_mday);
	});

	// --- the cast ---
	struct DialSave { int last = 0; bool have = false; int x = 0, y = 0, w = 0, h = 0; std::vector<uint8_t> px; };
	auto dial = std::make_shared<DialSave>();
	vm.setKernel("Animate", [G, dial, txt](Vm &v, int argc, Value *a) {
		if (a[0].isZero()) {
			if (G->transitionPending) { G->runTransition(); G->picNotValid = false; }
			return Value();
		}
		// Jones: the week's time dial is drawn straight onto the picture (DrawCel, baked into the background), and when the next
		// player's turn resets the time to 0 the game never paints the empty dial back, so the last player's red dial would stay.
		// Keep the clean background behind the dial while the time is 0 and put it back when the time returns to 0.
		{
			int t = v.global(323).s();
			Value tk = v.global(417);   // the dial's view object
			if (v.objectAt(tk) && prop(v, tk, "view") == 270) {
				const View *vw = G->view(270);
				int cx = prop(v, tk, "x"), cy = prop(v, tk, "y");
				int l = 9999, tp = 9999, r = -1, b = -1;
				if (vw) for (const Loop &lp : vw->loops) for (const Cel &ce : lp.cels) {
					l = std::min(l, cx - ce.w / 2); tp = std::min(tp, cy - ce.h + 1);
					r = std::max(r, cx - ce.w / 2 + ce.w); b = std::max(b, cy - ce.h + 1 + ce.h);
				}
				l = std::max(l, 0); tp = std::max(tp, 0); r = std::min(r, (int)kScreenW); b = std::min(b, (int)kScreenH);
				if (r > l && b > tp) {
					if (t == 0 && dial->last == 0 && !dial->have) {
						dial->x = l; dial->y = tp; dial->w = r - l; dial->h = b - tp;
						dial->px.assign((size_t)dial->w * dial->h, 0);
						for (int j = 0; j < dial->h; j++) for (int i = 0; i < dial->w; i++) dial->px[(size_t)j * dial->w + i] = G->bg[(size_t)(dial->y + j) * kScreenW + dial->x + i];
						dial->have = true;
					} else if (t == 0 && dial->last > 0 && dial->have) {
						for (int j = 0; j < dial->h; j++) for (int i = 0; i < dial->w; i++) G->bg[(size_t)(dial->y + j) * kScreenW + dial->x + i] = dial->px[(size_t)j * dial->w + i];
					}
				}
			}
			dial->last = t;
		}
		bool cycle = argc > 1 && a[1].s() != 0;
		std::vector<Value> objs = listValues(v, a[0]);
		if (cycle) {
			for (Value o : objs) {
				if (!v.objectAt(o)) continue;
				if (prop(v, o, "signal") & 0x0100) continue;   // frozen
				v.send(o, "doit");
			}
			objs = listValues(v, a[0]);   // doit may add or dispose objects
		}
		G->screen = G->bg;
		G->pri = G->bgPri;
		std::vector<Cast> order;
		size_t n = 0;
		for (Value o : objs) {
			if (!v.objectAt(o)) continue;
			int sig = prop(v, o, "signal");
			if (sig & 0x0008) { n++; continue; }   // hidden
			int y = prop(v, o, "y");
			int pr = (sig & 0x0010) ? prop(v, o, "priority") : G->priorityForY(y);
			order.push_back({o, pr, y, n++});
		}
		std::stable_sort(order.begin(), order.end(), [](const Cast &p, const Cast &q) { return p.pri != q.pri ? p.pri < q.pri : p.y != q.y ? p.y < q.y : p.order < q.order; });
		std::vector<Graphics::DrawnCel> drawn;
		for (Cast &c : order) {
			int sig = prop(v, c.obj, "signal");
			const View *vw = G->view(prop(v, c.obj, "view"));
			if (!vw) continue;
			int lp = prop(v, c.obj, "loop"), cl = prop(v, c.obj, "cel");
			if (lp < 0 || lp >= (int)vw->loops.size()) continue;
			// A mirrored loop's table entry already points at the cels it shows (shared with the loop it mirrors): draw
			// them flipped. The byte after the cel count is not a loop number (as in ScummVM); Wild Willy's hold-up and
			// run (view 340 loops 3, 7) and the win scene's leaps and streamers (609 loops 3, 5) have 0 there.
			const Loop *L = &vw->loops[lp];
			const bool mirror = L->mirror;
			if (L->cels.empty()) continue;
			if (cl >= (int)L->cels.size()) cl = (int)L->cels.size() - 1;
			if (cl < 0) cl = 0;
			const Cel &ce = L->cels[cl];
			int x = prop(v, c.obj, "x"), y = prop(v, c.obj, "y"), z = prop(v, c.obj, "z");
			int dx = mirror ? -ce.dx : ce.dx;
			int left = x + dx - ce.w / 2, bottom = y + ce.dy - z + 1, top = bottom - ce.h;
			setProp(v, c.obj, "nsLeft", left); setProp(v, c.obj, "nsTop", top);
			setProp(v, c.obj, "nsRight", left + ce.w); setProp(v, c.obj, "nsBottom", bottom);
			if (!(sig & 0x0010)) setProp(v, c.obj, "priority", c.pri);
			bool bake = (sig & 0x8000) && (sig & 0x0020);
			G->blitCel(ce, left, top, c.pri, mirror, bake, prop(v, c.obj, "view"));
			int lpIdx = (int)(L - &vw->loops[0]);
			drawn.push_back({(uint32_t)(c.obj.seg << 16 | c.obj.off), prop(v, c.obj, "view"), lpIdx, cl, left, top, c.pri, mirror});
		}
		// Put Displayed text back on top of the objects it was drawn over; drop it once they are gone.
		txt->cast = objs;
		G->textOverlay.clear();
		for (size_t i = 0; i < txt->items.size();) {
			TextOver &it = txt->items[i];
			bool alive = false;
			for (Value o : it.over) if (std::find_if(objs.begin(), objs.end(), [&](const Value &q) { return q.seg == o.seg && q.off == o.off; }) != objs.end() && v.objectAt(o)) alive = true;
			if (!alive) { txt->items.erase(txt->items.begin() + i); continue; }
			for (const TextPix &tp : it.px) { G->screen[tp.off] = tp.color; G->textOverlay.push_back({tp.off, tp.color}); }
			i++;
		}
		for (Value o : objs)
			if (v.objectAt(o) && (prop(v, o, "signal") & 0x8000)) v.send(o, "delete");
		G->framePrev = std::move(G->frameCur);
		G->frameCur = std::move(drawn);
		bool ease = G->smooth && G->framesValid && !G->framePrev.empty();
		if (G->transitionPending) { G->runTransition(); G->picNotValid = false; }   // a new picture comes in with its style
		else if (ease) G->renderEased(0.0f);   // shown one game frame late, moving toward this one
		else G->present();
		G->framesValid = true;
		return Value();
	});
}

} // namespace jones
