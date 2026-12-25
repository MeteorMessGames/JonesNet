// jonesctl <game folder> [more folders] -- headless, command-driven play of the real engine.
// Reads commands from stdin (one per line) and prints results; the game only advances when told to.
//   run N              advance N event polls (about N/3 game ticks when idle)
//   click X Y [r]      move to X,Y and click (r = right click), then advance a few polls
//   move X Y           move the pointer
//   key CODE           send a key (13 Enter, 27 Esc, 32 space, or the character code)
//   type TEXT          send each character as a key press
//   shot FILE.png      write the screen (320x200) as a PNG
//   info               frames, polls, week, call depth, screen checksum, saves
//   save [DESC]        request a save (it is written at the next top-level wait, so follow with run)
//   saves              list saved games
//   load [N|PATH]      restore saved game N in the list (default newest)
//   global N           show global variable N
//   stub               list kernels that were stubbed so far
//   quit
// A line "ready" is printed whenever the game is waiting for the next command.
#include <algorithm>
#include "version.h"
#include "audio.h"
#include "captions.h"
#include "graphics.h"
#include "kernels.h"
#include "log.h"
#include "pngwrite.h"
#include "vm.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <iostream>
#include <array>
#include <map>
#include <memory>
#include <sstream>
#include <string>

using namespace jones;

struct QuitRig {};

struct Rig : Frontend {
	long polls = 0, frames = 0, runLeft = 0;
	const uint8_t *last = nullptr;
	Palette lastPal;
	std::deque<InputEvent> events;
	int mx = 160, my = 100;
	SoundSystem *snd = nullptr;
	int soundTicks = 0;
	std::function<void(const std::string &, std::istringstream &)> command;   // set by main

	std::deque<std::vector<uint8_t>> ring;   // the last few presented screens (palette indices)
	Palette ringPal;
	void present(const uint8_t *s, const Palette &p) override {
		frames++; last = s; lastPal = p; log::beat();
		if (ring.empty() || memcmp(ring.back().data(), s, 320 * 200) != 0) changed++;
		ring.emplace_back(s, s + 320 * 200); ringPal = p;
		if (ring.size() > 60) ring.pop_front();
	}
	bool mousePos(int &x, int &y) override { x = mx; y = my; return true; }
	void warpMouse(int x, int y) override { mx = x; my = y; }
	void waitUntil(int ticks) override {
		static std::vector<int16_t> buf(735 * 2);
		if (snd) snd->advanceTo((uint32_t)ticks);   // game-clock sound, exactly as in the real game
		while (snd && soundTicks < ticks) { snd->render(buf.data(), 735); soundTicks++; }   // (keeps the synth's voices flowing)
		if (refreshPointer && smoothTest) { refreshPointer(1.0f / 3); refreshPointer(2.0f / 3); }   // what a real display would show in between
	}
	bool smoothTest = false;
	long changed = 0;   // presented frames that differed from the one before
	void push(int type, int msg, int mod = 0) { InputEvent e; e.type = type; e.message = msg; e.modifiers = mod; e.x = mx; e.y = my; events.push_back(e); }
	void idle(int n) { for (int i = 0; i < n; i++) events.push_back(InputEvent()); }
	// Input log: every event handed to the game, keyed by poll number; replaying it must reproduce the game exactly.
	std::vector<std::pair<long, InputEvent>> inputLog;
	std::map<long, InputEvent> schedule;
	std::map<long, std::function<void()>> actions;       // run at an exact poll (e.g. the end-of-recording snapshot request)
	std::map<long, std::pair<int, int>> mouseSchedule;   // pointer positions from a recording's mouse.txt
	bool recording = false;
	std::vector<std::array<long, 3>> mouseLog;   // while recording: the pointer at the start of each poll where it changed
	int loggedX = -1, loggedY = -1;
	bool trackedReplay = false;   // the replay came with a mouse.txt
	bool pollEvent(InputEvent &e) override {
		polls++;
		{ auto a = actions.find(polls); if (a != actions.end()) { auto f = a->second; actions.erase(a); f(); } }
		{ auto m = mouseSchedule.find(polls); if (m != mouseSchedule.end()) { mx = m->second.first; my = m->second.second; mouseSchedule.erase(m); } }
		if (recording && (mx != loggedX || my != loggedY)) { mouseLog.push_back({polls, mx, my}); loggedX = mx; loggedY = my; }
		for (;;) {
			auto sc = schedule.find(polls);
			if (sc != schedule.end()) { e = sc->second; schedule.erase(sc); if (!trackedReplay) { mx = e.x; my = e.y; } return true; }   // with a pointer track the track decides: an event's x,y can predate a warp by the game
			if (!events.empty()) { e = events.front(); events.pop_front(); if (e.type != 0 && recording) inputLog.push_back({polls, e}); return e.type != 0; }
			if (runLeft > 0) { runLeft--; return false; }
			printf("ready\n"); fflush(stdout);
			std::string line;
			if (!std::getline(std::cin, line)) throw QuitRig();
			std::istringstream in(line);
			std::string cmd;
			in >> cmd;
			if (cmd.empty() || cmd[0] == '#') continue;
			command(cmd, in);
		}
	}
};

static std::string objName(Vm &v, Obj *o) { return o->props.size() > 3 ? v.readString(o->props[3]) : std::string(); }

int main(int argc, char **argv) {
	if (argc < 2) { fprintf(stderr, "usage: %s <game folder> [<second folder>]\n", argv[0]); return 2; }
	log::open("jonesctl.log");
	log::installCrashHandlers();
	std::string floppy, cd;
	for (int i = 1; i < argc; i++) {
		ResourceManager probe;
		if (!probe.open(argv[i])) { fprintf(stderr, "%s\n", probe.error().c_str()); return 1; }
		(probe.layout().find("6/26") == 0 ? floppy : cd) = argv[i];
	}
	AssetPolicy pol;
	pol.setAll(cd.empty() ? 0 : 1);
	if (const char *e = getenv("JONES_ASSETS")) pol.setAll(!strcmp(e, "floppy") ? 0 : 1);
	if (const char *e = getenv("JONES_POLICY")) if (strlen(e) == 4) { pol.logic = e[0] - '0'; pol.graphics = e[1] - '0'; pol.sound = e[2] - '0'; pol.speech = e[3] - '0'; }   // e.g. 0011
	if (const char *e = getenv("JONES_SPEECHDATA")) pol.speech = !strcmp(e, "floppy") ? 0 : 1;   // test the speech-data setting alone
	ResourceManager rm;
	if (!rm.openSet(floppy, cd, pol)) { fprintf(stderr, "%s\n", rm.error().c_str()); return 1; }
	const std::string key = rm.layout() + ":" + std::to_string(rm.entries().size()) + ":" + std::to_string(pol.logic);
	SoundSystem snd(rm);
	snd.selectMusic("sb");
	Rig rig;
	rig.snd = &snd;
	snd.setExternalClock(true);

	Captions caps;   // JONES_CAPTIONS=1: captions from captions.txt in the CD folder, as Settings > Sound > Captions
	if (getenv("JONES_CAPTIONS") && !cd.empty()) caps.load({cd});
	std::unique_ptr<Graphics> gfx;
	std::unique_ptr<Vm> vm;
	std::shared_ptr<SaveService> saves;
	std::string restoreFile;
	auto build = [&]() {
		snd.reset(); rig.soundTicks = 0;   // a fresh game starts with no sounds and its clock at zero, as in jones
		gfx = std::make_unique<Graphics>(rm);
		gfx->setFrontend(&rig);
		vm = std::make_unique<Vm>(rm);
		vm->setStubMissing(true);
		vm->compatRev = getenv("JONES_RULES") ? atoi(getenv("JONES_RULES")) : JONES_REPLAY_REV;   // the newest replay rules, as a local game; JONES_RULES=n for an older online game's
		vm->boot();
		registerKernels(*vm);
		registerGraphicsKernels(*vm, *gfx);
		if (getenv("JBARHOST")) { gfx->barAllowed = []() { return true; }; gfx->barAction = [](int c) { printf("bar action %d\n", c); fflush(stdout); }; }   // test: behave like an online game (host-only bar)
		registerSoundKernels(*vm, snd);
		saves = registerSaveKernels(*vm, *gfx, key);
		registerRules(*vm, *gfx);
		registerDeterminism(*vm, *gfx);
		gfx->houseRules = getenv("JONES_HOUSE_RULES") != nullptr;   // off, as in a hot-seat game; set to test the online rules
		gfx->notice = [](const std::string &m) { printf("NOTICE: %s\n", m.c_str()); };
		if (caps.size()) gfx->caption = [&]() { return captionNow(caps, snd, *vm); };
		saves->chooser = [&](const std::vector<SaveInfo> &l) { return l.empty() ? std::string() : l[0].path; };
	};

	rig.command = [&](const std::string &cmd, std::istringstream &in) {
		if (cmd == "run") { long n = 1; in >> n; rig.runLeft = n; }
		else if (cmd == "move") { in >> rig.mx >> rig.my; rig.push(0, 0); rig.idle(1); }
		else if (cmd == "click") {
			std::string r; in >> rig.mx >> rig.my >> r;
			rig.idle(2);
			rig.push(1, 0, r == "r" ? 3 : r == "m" ? 4 : 0); rig.idle(2);
			rig.push(2, 0, r == "r" ? 3 : r == "m" ? 4 : 0); rig.idle(4);
		}
		else if (cmd == "joy") {   // joy dir <0-8> | joy press <1|2>: gamepad events as joystick.drv sends them
			std::string what; int n = 0; in >> what >> n;
			if (what == "dir") rig.push(0x40, n);
			else { rig.push(0x100, 0, n == 2 ? 3 : 0); rig.push(0x200, 0, n == 2 ? 3 : 0); }
			rig.idle(2);
		}
		else if (cmd == "key") { int k = 0; in >> k; rig.push(4, k); rig.push(8, k); rig.idle(2); }
		else if (cmd == "type") {
			std::string t; std::getline(in >> std::ws, t);
			for (char c : t) { rig.push(4, (unsigned char)c); rig.push(8, (unsigned char)c); rig.idle(1); }
		}
		else if (cmd == "shot") {
			std::string path; in >> path;
			if (!rig.last) { printf("error: nothing drawn yet\n"); return; }
			std::vector<uint8_t> rgba(320 * 200 * 4);
			for (int i = 0; i < 320 * 200; i++) { uint8_t c = rig.last[i]; rgba[i * 4] = rig.lastPal.r[c]; rgba[i * 4 + 1] = rig.lastPal.g[c]; rgba[i * 4 + 2] = rig.lastPal.b[c]; rgba[i * 4 + 3] = 255; }
			printf(writePng(path, 320, 200, rgba) ? "shot %s\n" : "error: cannot write %s\n", path.c_str());
		}
		else if (cmd == "info") {
			uint32_t sum = 0;
			if (rig.last) for (int i = 0; i < 320 * 200; i++) sum = sum * 31 + rig.last[i];
			printf("changed=%ld polls=%ld frames=%ld depth=%d week=%d quit=%d screen=%08x saves=%zu pointer=%d,%d\n", rig.changed, rig.polls, rig.frames, vm->depth(),
			       (int)vm->global(372).s(), (int)!vm->global(4).isZero(), sum, saves->list().size(), rig.mx, rig.my);
		}
		else if (cmd == "save") { std::string d; std::getline(in >> std::ws, d); saves->requestSave(d.empty() ? "rig save" : d); printf("save requested (written at next top-level wait)\n"); }
		else if (cmd == "saves") { int i = 0; for (auto &s : saves->list()) printf("%d  %s  %s\n", i++, s.path.c_str(), describeSave(s).c_str()); }
		else if (cmd == "load") {
			std::string a; in >> a;
			auto l = saves->list();
			bool isFile = a.find('/') != std::string::npos || a.find(".sav") != std::string::npos;   // a recording's start.sav / end.sav
			if (l.empty() && !isFile) { printf("error: no saves\n"); return; }
			std::string path = a.empty() ? l[0].path : (isdigit((unsigned char)a[0]) && (size_t)atoi(a.c_str()) < l.size() ? l[atoi(a.c_str())].path : a);
			rig.polls = 0;   // input logs count polls from the snapshot they were recorded on
			rig.schedule.clear();
			rig.mouseSchedule.clear();
			rig.actions.clear();
			throw RestoreRequested{path};
		}
		else if (cmd == "newgame") {   // throw the running game away and start a fresh one in the same process (as the host does for online games)
			rig.polls = 0; rig.schedule.clear(); rig.mouseSchedule.clear(); rig.actions.clear();
			throw RestoreRequested{""};
		}
		else if (cmd == "global") {
			int n = 0; in >> n;
			Value g = vm->global(n);
			printf("global %d = %04x:%04x  %s\n", n, g.seg, g.off, vm->describe(g).c_str());
		}
		else if (cmd == "obj") {   // obj g<N> | obj <seg>:<off>  -- every property of an object, with selector names
			std::string a; in >> a;
			Value v;
			if (!a.empty() && a[0] == 'g') v = vm->global(atoi(a.c_str() + 1));
			else { unsigned sg = 0, of = 0; sscanf(a.c_str(), "%x:%x", &sg, &of); v.seg = (uint16_t)sg; v.off = (uint16_t)of; }
			Obj *o = vm->objectAt(v);
			if (!o) { printf("error: not an object\n"); return; }
			Obj *cls = o->isClass ? o : (o->props.size() > 1 ? vm->classByNumber(o->props[1].off) : nullptr);
			printf("%s\n", vm->describe(v).c_str());
			for (int n = 0; n < 1000; n++) {   // which script owns this object's segment
				bool has = false;
				for (auto &e : vm->resources().entries()) if (e.number == n && !strcmp(resTypeName(e.type), "script")) has = true;
				if (!has) continue;
				ScriptRT *sc = vm->loadScript((uint16_t)n);
				if (sc && sc->seg == o->seg) { printf("  (in script %d)\n", n); break; }
			}
			for (size_t i = 0; i < o->props.size(); i++) {
				std::string nm = cls && cls->def && i < cls->def->propSelectors.size() && cls->def->propSelectors[i] < vm->selectorNames().size() ? vm->selectorNames()[cls->def->propSelectors[i]] : "?";
				printf("  [%zu] %-14s %s\n", i, nm.c_str(), vm->describe(o->props[i]).c_str());
			}
		}
		else if (cmd == "send") {   // send g<N>|<seg>:<off> <selector> [value...]  -- debugging: call a method or set a property
			std::string o, sel; in >> o >> sel;
			Value v;
			if (!o.empty() && o[0] == 'g') v = vm->global(atoi(o.c_str() + 1));
			else { unsigned sg = 0, of = 0; sscanf(o.c_str(), "%x:%x", &sg, &of); v.seg = (uint16_t)sg; v.off = (uint16_t)of; }
			std::vector<Value> args; std::string t;
			while (in >> t) {   // an argument: a number, g<N> (a global's value) or <seg>:<off>
				unsigned sg = 0, of = 0;
				if (t[0] == 'g') args.push_back(vm->global(atoi(t.c_str() + 1)));
				else if (t.find(':') != std::string::npos && sscanf(t.c_str(), "%x:%x", &sg, &of) == 2) { Value a; a.seg = (uint16_t)sg; a.off = (uint16_t)of; args.push_back(a); }
				else args.push_back(I(atoi(t.c_str())));
			}
			try { Value r = vm->send(v, sel, args); printf("%s %s -> %d\n", o.c_str(), sel.c_str(), (int)r.s()); }
			catch (const VmError &e) { printf("error: %s\n", e.what()); }
		}
		else if (cmd == "setglobal") { int n = 0, val = 0; in >> n >> val; vm->global(n) = I(val); printf("global %d set to %d\n", n, val); }   // debugging: poke a game variable
		else if (cmd == "findval") {   // findval <seg> <off>: every object property (and global) holding that pointer value
			unsigned sg = 0, of = 0; in >> sg >> of;
			for (int n = 0; n < 1000; n++) {
				bool has = false;
				for (auto &e : vm->resources().entries()) if (e.number == n && !strcmp(resTypeName(e.type), "script")) has = true;
				if (!has) continue;
				ScriptRT *sc = vm->loadScript((uint16_t)n);
				if (!sc) continue;
				for (size_t i = 0; i < sc->locals.size(); i++) if (sc->locals[i].seg == sg && sc->locals[i].off == of) printf("script %d local %zu\n", n, i);
				for (auto &kv : sc->objs) {
					Obj *o = kv.second.get();
					for (size_t i = 0; i < o->props.size(); i++)
						if (o->props[i].seg == sg && o->props[i].off == of) { Value v; v.seg = sc->seg; v.off = kv.first; printf("script %d (seg %u) %s prop[%zu]\n", n, sc->seg, vm->describe(v).c_str(), i); }
				}
			}
		}
		else if (cmd == "names") {   // names <text>: every object in every script whose name contains the text (case-insensitive)
			std::string a; in >> a;
			for (char &c : a) c = (char)tolower((unsigned char)c);
			for (auto &e : vm->resources().entries()) {
				if (strcmp(resTypeName(e.type), "script")) continue;
				ScriptRT *sc = vm->loadScript((uint16_t)e.number);
				if (!sc) continue;
				for (auto &kv : sc->objs) {
					std::string n = objName(*vm, kv.second.get());
					std::string l = n;
					for (char &c : l) c = (char)tolower((unsigned char)c);
					if (l.find(a) != std::string::npos) printf("script %d  %04x:%04x  %s\n", e.number, sc->seg, kv.first, n.c_str());
				}
			}
		}
		else if (cmd == "objs") {   // objs <script number>: every object of that script with its property values
			int n = 0; in >> n;
			ScriptRT *sc = vm->loadScript((uint16_t)n);
			if (!sc) { printf("error: no such script\n"); return; }
			std::vector<uint16_t> keys;
			for (auto &kv : sc->objs) keys.push_back(kv.first);
			std::sort(keys.begin(), keys.end());
			for (uint16_t k : keys) {
				Obj *o = sc->objs[k].get();
				Value v; v.seg = sc->seg; v.off = k;
				printf("%04x %s:", k, vm->describe(v).c_str());
				for (size_t i = 4; i < o->props.size(); i++) printf(" %s", vm->describe(o->props[i]).c_str());
				printf("\n");
			}
		}
		else if (cmd == "down" || cmd == "up") {   // raw mouse button events at the pointer (for dragging)
			int x = rig.mx, y = rig.my;
			in >> x >> y;
			rig.mx = x; rig.my = y;
			rig.push(cmd == "down" ? 1 : 2, 0);
			rig.idle(4);
		}
		else if (cmd == "smooth") { std::string a; in >> a; rig.smoothTest = gfx->smooth = (a != "off"); printf("smooth motion %s\n", gfx->smooth ? "on" : "off"); }
		else if (cmd == "ring") {   // write the last presented screens as PREFIX_0.png ...
			std::string pre; in >> pre;
			int n = 0;
			for (auto &f : rig.ring) {
				std::vector<uint8_t> rgba(320 * 200 * 4);
				for (int i = 0; i < 320 * 200; i++) { uint8_t c = f[i]; rgba[i * 4] = rig.ringPal.r[c]; rgba[i * 4 + 1] = rig.ringPal.g[c]; rgba[i * 4 + 2] = rig.ringPal.b[c]; rgba[i * 4 + 3] = 255; }
				writePng(pre + "_" + std::to_string(n++) + ".png", 320, 200, rgba);
			}
			printf("ring %d\n", n);
		}
		else if (cmd == "easetest") {   // synthetic check of the eased drawing: view 282 moving from x=20 to x=80
			std::string pre; in >> pre;
			gfx->smooth = true;
			std::fill(gfx->bg.begin(), gfx->bg.end(), 0); std::fill(gfx->bgPri.begin(), gfx->bgPri.end(), 0);
			gfx->framePrev = {{7u, 282, 0, 0, 20, 40, 5, false}};
			gfx->frameCur = {{7u, 282, 0, 1, 60, 52, 5, false}};
			gfx->framesValid = true; gfx->dirty = false;
			for (int i = 0; i < 3; i++) {
				gfx->renderEased(i * 0.5f);
				std::vector<uint8_t> rgba(320 * 200 * 4);
				for (int j = 0; j < 320 * 200; j++) { uint8_t c = rig.ring.back()[j]; rgba[j * 4] = rig.ringPal.r[c]; rgba[j * 4 + 1] = rig.ringPal.g[c]; rgba[j * 4 + 2] = rig.ringPal.b[c]; rgba[j * 4 + 3] = 255; }
				writePng(pre + "_" + std::to_string(i) + ".png", 320, 200, rgba);
			}
			printf("easetest done\n");
		}
		else if (cmd == "record") { rig.recording = true; rig.inputLog.clear(); rig.mouseLog.clear(); rig.loggedX = rig.loggedY = -1; printf("recording inputs\n"); }
		else if (cmd == "dump") {
			std::string f; in >> f;
			std::ofstream o(f);
			for (auto &pe : rig.inputLog) o << pe.first << ' ' << pe.second.type << ' ' << pe.second.message << ' ' << pe.second.modifiers << ' ' << pe.second.x << ' ' << pe.second.y << '\n';
			size_t slash = f.rfind('/');
			std::ofstream mo((slash == std::string::npos ? std::string() : f.substr(0, slash + 1)) + "mouse.txt");   // the pointer track, which replay reads back
			for (auto &m : rig.mouseLog) mo << m[0] << ' ' << m[1] << ' ' << m[2] << '\n';
			printf("dumped %zu inputs and %zu pointer moves\n", rig.inputLog.size(), rig.mouseLog.size());
		}
		else if (cmd == "replay") {
			std::string f; in >> f;
			std::ifstream i(f);
			long n; InputEvent e; int cnt = 0;
			while (i >> n >> e.type >> e.message >> e.modifiers >> e.x >> e.y) { rig.schedule[n] = e; cnt++; }
			size_t slash = f.rfind('/');
			std::ifstream mi((slash == std::string::npos ? std::string() : f.substr(0, slash + 1)) + "mouse.txt");   // a recording's pointer track
			long mp; int mxx, myy, mcnt = 0;
			while (mi >> mp >> mxx >> myy) { rig.mouseSchedule[mp] = {mxx, myy}; mcnt++; }
			rig.trackedReplay = mcnt > 0;
			{   // a recording's info.txt says at which poll the end snapshot was requested
				std::ifstream info((slash == std::string::npos ? std::string() : f.substr(0, slash + 1)) + "info.txt");
				std::string line;
				while (std::getline(info, line)) {
					long ep;
					if (sscanf(line.c_str(), "end request poll: %ld", &ep) == 1 && ep >= 0) rig.actions[ep] = [&]() { saves->requestSave("rec end", true); };
				}
			}
			printf("replaying %d inputs%s\n", cnt, mcnt ? (" and " + std::to_string(mcnt) + " pointer moves").c_str() : "");
		}
		else if (cmd == "hash") {   // checksum of the whole game state and the screen
			std::vector<uint8_t> st = vm->saveState();
			uint64_t h = 1469598103934665603ull;
			for (uint8_t b : st) { h ^= b; h *= 1099511628211ull; }
			uint32_t sum = 0;
			if (!rig.ring.empty()) for (int i = 0; i < 320 * 200; i++) sum = sum * 31 + rig.ring.back()[i];
			printf("state=%016llx (%zu bytes) screen=%08x polls=%ld\n", (unsigned long long)h, st.size(), sum, rig.polls);
		}
		else if (cmd == "stub") { for (auto &s : vm->stubLog()) printf("stubbed: %s\n", s.c_str()); }
		else if (cmd == "quit") throw QuitRig();
		else printf("error: unknown command '%s'\n", cmd.c_str());
	};

	bool restarting = false;
	std::vector<uint8_t> restartSegment;
	try {
		for (bool run = true; run;) {
			run = false;
			build();
			if (restarting) { vm->restarting = true; vm->memorySegment = restartSegment; restarting = false; }
			rig.events.clear();
			try {
				if (restoreFile.empty()) vm->send(vm->gameObject(), "play");
				else {
					std::string f = restoreFile, err;
					restoreFile.clear();
					printf("restoring %s\n", f.c_str());
					if (!resumeFromSave(*vm, f, &err)) { printf("error: could not restore: %s\n", err.c_str()); return 1; }
				}
				printf("game ended\n");
			} catch (const RestoreRequested &r) { restoreFile = r.file; run = true; }
			catch (const RestartGameRequested &) { printf("game restarts itself\n"); restartSegment = vm->memorySegment; restarting = true; restoreFile.clear(); run = true; }
		}
	} catch (const QuitRig &) {
	} catch (const KernelMissing &k) {   // before VmError, which it derives from
		printf("stopped at unimplemented kernel %s\n", k.name.c_str());
		return 3;
	} catch (const VmError &e) {
		printf("VM error: %s\n", e.what());
		LOGE("VM error: %s", e.what());
		return 1;
	}
	return 0;
}
