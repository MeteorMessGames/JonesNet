// jones <game dir> [<second game dir>] [options]: runs the game in an SDL2 window.
// A floppy and a CD folder can be given together; F5 swaps between them, F6 opens the settings menu.
#include "skin.h"
#include "graphics.h"
#include "kernels.h"
#include "audio.h"
#include "audio_sdl.h"
#include "sdl_frontend.h"
#include "log.h"
#include "online_ui.h"
#include "recorder.h"
#include "turnplay.h"
#include "captions.h"
#include "chatlog.h"
#include "update_ui.h"
#include "version.h"
#include <chrono>
#include <mutex>
#include <random>
#include <thread>
#include <SDL.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <string>

using namespace jones;

struct PlayOnline { int gid; };   // thrown out of the VM: start (or resume) an online game

struct Config {
	std::string floppy, cd;
	AssetPolicy policy;
	std::string music = "mt32", speech = "auto";   // auto: CD-quality speech when the disc image is available
	int scale = 3;
	int crt = 0, dscale = 0, square = 0, smooth = 1, captions = 1, captionWords = 0, volMusic = 100, volSfx = 100, volSpeech = 100;
	std::string server = JONES_DEFAULT_SERVER, netName, netToken;   // set at build time (engine/server.url); server= in this file or JONES_SERVER override it
	int lastSeen = 0;   // newest build this copy has run (What's new is shown once after an update)
	int liveGame = 0;   // the live game this copy last played: offered again at start (reconnect screen) until it ends
	bool download = true;
};

static const char *kCfgFile = "jones.cfg";

static bool loadConfig(Config &c) {
	std::ifstream f(kCfgFile);
	if (!f) return false;
	std::string line;
	while (std::getline(f, line)) {
		size_t eq = line.find('=');
		if (eq == std::string::npos) continue;
		std::string k = line.substr(0, eq), v = line.substr(eq + 1);
		if (k == "music") c.music = v; else if (k == "speech") c.speech = v;
		else if (k == "logic") c.policy.logic = atoi(v.c_str());
		else if (k == "graphics") c.policy.graphics = atoi(v.c_str());
		else if (k == "sound") c.policy.sound = atoi(v.c_str());
		else if (k == "speechdata") c.policy.speech = atoi(v.c_str());
		else if (k == "crt") c.crt = atoi(v.c_str());
		else if (k == "scale") c.dscale = atoi(v.c_str());
		else if (k == "square") c.square = atoi(v.c_str());
		else if (k == "smooth") c.smooth = atoi(v.c_str());
		else if (k == "captions") c.captions = atoi(v.c_str());
		else if (k == "server") c.server = v;
		else if (k == "netname") c.netName = v;
		else if (k == "nettoken") c.netToken = v;
		else if (k == "volmusic") c.volMusic = atoi(v.c_str());
		else if (k == "volsfx") c.volSfx = atoi(v.c_str());
		else if (k == "captionwords") c.captionWords = v == "spoken" ? 1 : 0;
		else if (k == "volspeech") c.volSpeech = atoi(v.c_str());
		else if (k == "floppy" && c.floppy.empty()) c.floppy = v;
		else if (k == "cd" && c.cd.empty()) c.cd = v;
		else if (k == "lastseen") c.lastSeen = atoi(v.c_str());
		else if (k == "livegame") c.liveGame = atoi(v.c_str());
	}
	if (c.server.empty()) c.server = JONES_DEFAULT_SERVER;
	return true;
}

static void saveConfig(const Config &c) {
	std::ofstream f(kCfgFile);
	f << "music=" << c.music << "\nspeech=" << c.speech << "\nlogic=" << c.policy.logic << "\ngraphics=" << c.policy.graphics
	  << "\nsound=" << c.policy.sound << "\nspeechdata=" << c.policy.speech << "\ncrt=" << c.crt << "\nscale=" << c.dscale << "\nsquare=" << c.square << "\nsmooth=" << c.smooth << "\ncaptions=" << c.captions << "\ncaptionwords=" << (c.captionWords ? "spoken" : "floppy") << "\nserver=" << c.server << "\nnetname=" << c.netName << "\nnettoken=" << c.netToken << "\nvolmusic=" << c.volMusic << "\nvolsfx=" << c.volSfx << "\nvolspeech=" << c.volSpeech << "\nfloppy=" << c.floppy << "\ncd=" << c.cd << "\nlastseen=" << c.lastSeen << "\nlivegame=" << c.liveGame << "\n";
}

// Floppy and CD builds use different resource map layouts; use that to tell the folders apart.
static void classify(Config &c, const std::string &dir) {
	ResourceManager probe;
	if (!probe.open(dir)) { fprintf(stderr, "%s\n", probe.error().c_str()); exit(1); }
	if (probe.layout() == "6/26") c.floppy = dir; else c.cd = dir;
}

static const char *catName(int i) { static const char *n[] = {"Logic (scripts, text)", "Graphics", "Sound data (music)", "Speech data"}; return n[i]; }
// Graphics, sound and speech data from one build; the scripts stay as they are (CD whenever the CD folder is there).
static void setAssets(AssetPolicy &p, int v) { p.graphics = p.sound = p.speech = v; }
static int &catRef(AssetPolicy &p, int i) { return i == 0 ? p.logic : i == 1 ? p.graphics : i == 2 ? p.sound : p.speech; }

// Cycles to the next working output of the given kind.
// Online: the game's goal meter (viewGoals) is the dialog up now.
static bool onGoalMeter(Vm &vm) {
	if (vm.global(502).isZero()) return false;
	Obj *o = vm.objectAt(vm.global(502));
	return o && o->props.size() > 3 && vm.readString(o->props[3]) == "viewGoals";
}

// DETAILS, beside the goal meter's DONE (view 250 loop 0 at 212,152), made of the game's own button art: its edges
// and colours, and letters taken from the other buttons' words. Held: the outline white, as the game's buttons
// show while pressed (HiliteControl swaps the port's black and white).
struct DetailsButton {
	static constexpr int kW = 44, kH = 9, kX = 212 - 4 - kW, kY = 152;
	bool built = false, failed = false;
	std::vector<int> px;
	bool build(Graphics &g) {
		if (failed) return false;
		failed = true;
		std::map<char, std::vector<std::vector<bool>>> glyph;
		int blk = -1, hi = -1, fill = -1, lo = -1, txt = -1;
		const struct { int loop; const char *word; } src[] = {{0, "DONE"}, {7, "SELECT"}, {3, "RELAX"}, {12, "RETIRE"}, {5, "SELL"}};
		for (auto &s : src) {
			std::vector<int> c; int w, h;
			if (!g.celPixels(250, s.loop, 0, c, w, h) || h < 9 || w < 12) return false;
			auto at = [&](int x, int y) { return c[(size_t)y * w + x]; };
			if (s.loop == 0) {
				blk = at(0, 0); hi = at(1, 1); fill = at(2, 2); lo = at(3, 7);
				std::map<int, int> n;
				for (int y = 2; y <= 6; y++) for (int x = 2; x < w - 2; x++) { int v = at(x, y); if (v != fill && v != hi && v != lo && v >= 0) n[v]++; }
				for (auto &e : n) if (txt < 0 || e.second > n[txt]) txt = e.first;
				if (txt < 0) return false;
			}
			std::vector<std::pair<int, int>> segs;
			for (int x = 0; x < w; x++) {
				bool on = false;
				for (int y = 2; y <= 6; y++) on |= at(x, y) == txt;
				if (!on) continue;
				if (!segs.empty() && segs.back().second == x - 1) segs.back().second = x; else segs.push_back({x, x});
			}
			if (segs.size() != strlen(s.word)) return false;
			for (size_t i = 0; i < segs.size(); i++) {
				if (glyph.count(s.word[i])) continue;
				auto &gl = glyph[s.word[i]];
				for (int y = 2; y <= 6; y++) { gl.emplace_back(); for (int x = segs[i].first; x <= segs[i].second; x++) gl.back().push_back(at(x, y) == txt); }
			}
		}
		const std::string word = "DETAILS";
		int tw = -1;
		for (char ch : word) { if (!glyph.count(ch)) return false; tw += (int)glyph[ch][0].size() + 1; }
		if (tw + 8 != kW) return false;
		px.assign((size_t)kW * kH, fill);
		auto put = [&](int x, int y, int v) { px[(size_t)y * kW + x] = v; };
		for (int x = 0; x < kW; x++) { put(x, 0, blk); put(x, kH - 1, blk); }
		for (int y = 0; y < kH; y++) { put(0, y, blk); put(kW - 1, y, blk); }
		for (int x = 1; x < kW - 1; x++) put(x, 1, hi);
		for (int y = 1; y < 8; y++) put(1, y, hi);
		for (int x = 2; x < kW - 1; x++) put(x, 7, lo);
		for (int y = 2; y < 7; y++) put(kW - 2, y, lo);
		int x0 = 4;
		for (char ch : word) {
			auto &gl = glyph[ch];
			for (int y = 0; y < 5; y++) for (size_t x = 0; x < gl[y].size(); x++) if (gl[y][x]) put(x0 + (int)x, 2 + y, txt);
			x0 += (int)gl[0].size() + 1;
		}
		outline = blk;
		built = true; failed = false;
		return true;
	}
	int outline = 0;
	void draw(uint8_t *frame, bool held) const {
		for (int y = 0; y < kH; y++) for (int x = 0; x < kW; x++) {
			int v = px[(size_t)y * kW + x];
			if (v < 0) continue;
			if (held && v == outline) v = 255;
			frame[(size_t)(kY + y) * 320 + kX + x] = (uint8_t)v;
		}
	}
};

// The game's button click (sound 23) for clicks the game never sees (DETAILS, buttons in a look at the game during
// another player's turn): rendered once, on the music output in use, by a sound system of its own.
static void clickSound(SoundSystem &snd) {
	static std::string done;
	if (done == snd.musicKey() || snd.musicKey().empty()) return;
	done = snd.musicKey();
	const std::string key = snd.musicKey(), sf = snd.soundfontInUse();
	const ResourceManager *rm = &snd.resources();
	std::thread([&snd, key, sf, rm]() {
		try {
			SoundSystem s(*rm);
			if (!sf.empty()) s.setSoundfont(sf);
			s.selectMusic(key);
			int h = s.init(23, true);
			if (!h) return;
			s.play(h, 1, 127);
			std::vector<int16_t> pcm((size_t)44100 / 2 * 2);
			for (size_t i = 0; i < pcm.size() / 2; i += 1024) s.render(&pcm[i * 2], (int)std::min<size_t>(1024, pcm.size() / 2 - i));
			size_t end = pcm.size();
			while (end > 2 && std::abs(pcm[end - 1]) < 8 && std::abs(pcm[end - 2]) < 8) end -= 2;
			pcm.resize(end);
			LOGI("button click ready (%zu ms on %s)", pcm.size() / 2 * 1000 / 44100, key.c_str());
			snd.setClick(std::move(pcm));
		} catch (...) {}
	}).detach();
}

static std::string nextDevice(SoundSystem &snd, DeviceKind kind, const std::string &cur, int dir) {
	const auto &dv = snd.devices();
	int n = (int)dv.size(), at = 0;
	for (int i = 0; i < n; i++) if (dv[i].key == cur) at = i;
	for (int k = 1; k <= n; k++) {
		const DeviceDesc &d = dv[((at + dir * k) % n + n) % n];
		if (d.kind == kind && snd.implemented(d.key)) return d.key;
	}
	return cur;
}

// Names short enough for the settings row (the long ones are in SoundSystem's device list).
static std::string deviceName(SoundSystem &snd, const std::string &key) {
	static const std::map<std::string, std::string> shortName = {
		{"sb", "AdLib / Sound Blaster"}, {"pas", "Pro Audio Spectrum"}, {"mt32", "Roland MT-32"}, {"gm", "General MIDI"}, {"cms", "Game Blaster (CMS)"},
		{"tandy", "Tandy 3-voice"}, {"ps1", "IBM PS/1"}, {"speaker", "PC speaker"}, {"dac-sb", "Sound Blaster DAC"},
		{"dac-tandy", "Tandy / PS/1 DAC"}, {"dac-disney", "Disney Sound Source"}, {"cdaudio", "CD audio tracks"}};
	auto it = shortName.find(key);
	if (it != shortName.end()) return it->second;
	for (auto &d : snd.devices()) if (d.key == key) return d.name;
	return key;
}

// Scrolling list of saved games; returns the chosen file or "" if cancelled.
static std::string chooseSave(SdlFrontend &fe, const std::vector<SaveInfo> &saves) {
	const size_t perPage = 10;
	size_t page = 0;
	std::string chosen;
	std::vector<int> map;   // row -> index into saves, -1 for paging rows
	fe.menu("LOAD GAME", [&](std::vector<MenuRow> &r) {
		r.clear(); map.clear();
		size_t pages = (saves.size() + perPage - 1) / perPage;
		if (page > 0) { r.push_back({"Newer saves ...", "", true}); map.push_back(-2); }
		for (size_t i = page * perPage; i < saves.size() && i < (page + 1) * perPage; i++) {
			r.push_back({describeSave(saves[i]), "", true});
			map.push_back((int)i);
		}
		if (page + 1 < pages) { r.push_back({"Older saves ...", "", true}); map.push_back(-3); }
		r.push_back({"Cancel", "", true}); map.push_back(-1);
		(void)pages;
	}, [&](int row, int) {
		int m = row < (int)map.size() ? map[row] : -1;
		if (m == -2) { if (page > 0) page--; return false; }
		if (m == -3) { page++; return false; }
		if (m >= 0) chosen = saves[m].path;
		return true;
	});
	return chosen;
}

// Reports when the game stops showing frames and stops handling the window for a few seconds (a real hang: the window
// would not answer), with what it was last doing. A picture that just stays still is not reported.
static int watchdog(void *) {
	unsigned long long last = log::beats();
	int quiet = 0;
	bool reported = false;
	for (;;) {
		SDL_Delay(1000);
		unsigned long long now = log::beats();
		if (now != last) { if (reported) LOGI("responding again"); last = now; quiet = 0; reported = false; continue; }
		if (++quiet >= 5 && !reported) { reported = true; LOGW("not responding for %d s; context: %s; now in: %s", quiet, log::context().c_str(), log::stepNow().c_str()); }
	}
	return 0;
}

// A short modal message (lines split at \n) with an OK row.
static void showNotice(SdlFrontend &fe, const char *title, const std::string &text) {
	LOGI("notice: %s", text.c_str());
	fe.menu(title, [&](std::vector<MenuRow> &r) {
		r.clear();
		size_t pos = 0;
		while (pos <= text.size()) { size_t nl = text.find('\n', pos); if (nl == std::string::npos) nl = text.size(); r.push_back({text.substr(pos, nl - pos), "", false}); pos = nl + 1; }
		r.push_back({"OK", "", true});
	}, [](int row, int) { return row >= 0; });
}

int main(int argc, char **argv) {
	log::open("jones.log");
	log::installCrashHandlers();
	{ std::string a; for (int i = 1; i < argc; i++) a += std::string(i > 1 ? " " : "") + argv[i]; LOGI("started: %s", a.c_str()); }
	updaterStartup();
	Config cfg;
	const bool hadConfig = loadConfig(cfg);
	int updatedFrom = 0;   // --updated <build>: the updater restarted us
	bool listDevices = false;
	std::vector<std::string> dirs;
	if (const char *e = getenv("JONES_MUSIC")) cfg.music = e;
	if (const char *e = getenv("JONES_SPEECH")) cfg.speech = e;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--scale") && i + 1 < argc) cfg.scale = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--music") && i + 1 < argc) cfg.music = argv[++i];
		else if (!strcmp(argv[i], "--speech") && i + 1 < argc) cfg.speech = argv[++i];
		else if (!strcmp(argv[i], "--floppy") && i + 1 < argc) cfg.floppy = argv[++i];
		else if (!strcmp(argv[i], "--cd") && i + 1 < argc) cfg.cd = argv[++i];
		else if (!strcmp(argv[i], "--crt")) cfg.crt = 1;
		else if (!strcmp(argv[i], "--no-crt")) cfg.crt = 0;
		else if (!strcmp(argv[i], "--no-download")) cfg.download = false;
		else if (!strcmp(argv[i], "--list-sound")) listDevices = true;
		else if (!strcmp(argv[i], "--no-update")) disableUpdates();
		else if (!strcmp(argv[i], "--updated") && i + 1 < argc) updatedFrom = atoi(argv[++i]);
		else dirs.push_back(argv[i]);
	}
	for (auto &d : dirs) classify(cfg, d);
	if (cfg.floppy.empty() && cfg.cd.empty()) {
		// Started with no folders and no config (a fresh copy, opened from a file manager): use the game folders the
		// package puts beside the program, if they are there.
		for (const char *name : {"jonescd", "jonesfloppy", "JONESCD", "JONESFLOPPY"}) {
			ResourceManager probe;
			if (!probe.open(name)) continue;
			if (probe.layout() == "6/26") { if (cfg.floppy.empty()) cfg.floppy = name; }
			else if (cfg.cd.empty()) cfg.cd = name;
		}
		if (!cfg.floppy.empty() || !cfg.cd.empty()) LOGI("game folders found beside the program: cd=%s floppy=%s", cfg.cd.c_str(), cfg.floppy.c_str());
	}
	if (cfg.floppy.empty() && cfg.cd.empty()) {
		fprintf(stderr, "usage: %s <game folder> [<second game folder>] [--music KEY] [--speech KEY] [--scale N] [--list-sound]\n"
		                "Give a floppy folder, a CD folder, or both (then Esc > Assets switches between them).\n", argv[0]);
		return 2;
	}
	// Policies pointing at a missing build fall back to the one that exists.
	if (cfg.floppy.empty()) cfg.policy.setAll(1);
	if (cfg.cd.empty()) cfg.policy.setAll(0);
	// The game always runs the CD scripts when the CD folder is there (the floppy scripts only for a floppy-only
	// install): graphics, sound and speech data can each come from either build, and changing them keeps the game.
	if (!cfg.cd.empty()) cfg.policy.logic = 1;

	if (listDevices) {
		ResourceManager rm;
		if (!rm.openSet(cfg.floppy, cfg.cd, cfg.policy)) { fprintf(stderr, "%s\n", rm.error().c_str()); return 1; }
		SoundSystem snd(rm);
		for (auto &d : snd.devices()) printf("%-10s %-9s %s%s\n", d.key.c_str(), d.kind == DeviceKind::Music ? "music" : "speech", d.name.c_str(), snd.implemented(d.key) ? "" : "  [not available]");
		printf("soundfont: %s\n", snd.findSoundfont().empty() ? "(none found; run once without --no-download, or set JONES_SF2)" : snd.findSoundfont().c_str());
		return 0;
	}

	OnlineSession online(getenv("JONES_SERVER") ? getenv("JONES_SERVER") : cfg.server);
	online.savedName = cfg.netName; online.savedToken = cfg.netToken;
	// Update check in the background from the start; its answer is used at the first screen and by the menus.
	struct UpdateState { std::mutex m; bool done = false; UpdateInfo info; uint64_t at = 0; };
	auto upd = std::make_shared<UpdateState>();
	auto startCheck = [upd](NetClient net) {
		std::thread([upd, net]() mutable {
			UpdateInfo i = checkForUpdate(net);
			std::lock_guard<std::mutex> g(upd->m);
			upd->info = i; upd->done = true; upd->at = SDL_GetTicks64();
		}).detach();
	};
	if (!updatesDisabled() && online.net.hasServer()) startCheck(online.net);
	// The newest answer, asking again (and waiting) when it is older than ten minutes or never came.
	auto freshUpdate = [&](bool wait) {
		{
			std::lock_guard<std::mutex> g(upd->m);
			if (upd->done && upd->info.ok && SDL_GetTicks64() - upd->at < 600000) return upd->info;
		}
		if (!wait) return UpdateInfo();
		UpdateInfo i = checkForUpdate(online.net);
		std::lock_guard<std::mutex> g(upd->m);
		upd->info = i; upd->done = true; upd->at = SDL_GetTicks64();
		return i;
	};
	SdlFrontend fe;
	UpdateUi updUi{fe, online.net, argc, argv, [&]() { saveConfig(cfg); }};
	bool startScreensDone = false;
#ifdef JONES_TEST_BUILD
	Recorder recorder(fe);
	// F10 records whatever is on screen, anywhere. In an offline game under way it also makes the exact-replay set,
	// which needs the game's save service (the pointers are set while a game is built and cleared after it).
	std::shared_ptr<SaveService> *recSaves = nullptr;
	const std::string *recKey = nullptr;
	fe.setF10([&]() {
		std::shared_ptr<SaveService> sv = recSaves ? *recSaves : nullptr;
		const bool online = sv && sv->disabled;
		recorder.toggle(online ? nullptr : sv, recKey ? *recKey : std::string(), online ? "an online game" : sv ? "an offline game (or its intro and setup)" : "start screens or menus, no game yet");
	});
#endif
	if (!fe.init(cfg.scale)) { LOGE("could not open the window"); return 1; }
	if (const char *c = getenv("JONES_CTL")) fe.ctlOpen(c);   // test control channel (tools/jctl.sh)
	SDL_CreateThread(watchdog, "watchdog", nullptr);
	fe.setScale(cfg.dscale);
	fe.setSquare(cfg.square);
	fe.setCrt(cfg.crt);

	std::string carrySave;   // a game saved just before an asset-change restart, to go on with afterwards
	int carryLogic = -1;
	for (bool again = true; again;) {
		again = false;
		ResourceManager rm;
		if (!rm.openSet(cfg.floppy, cfg.cd, cfg.policy)) { fprintf(stderr, "%s\n", rm.error().c_str()); return 1; }
		SoundSystem snd(rm);
		Captions captions;
		if (captions.load({"", cfg.cd})) LOGI("captions: %zu spoken lines", captions.size());
		if (cfg.download && (cfg.music == "mt32" || cfg.music == "gm") && snd.findSoundfont().empty()) {
			fe.setTitle("Jones in the Fast Lane - downloading the MT-32/GM soundfont (148 MB) ...");
			if (downloadSoundfont("FluidR3_GM.sf2")) snd.setSoundfont("FluidR3_GM.sf2");
			else fprintf(stderr, "Could not download the soundfont; using FM music instead. Put any GM .sf2 next to the program to enable MT-32/GM.\n");
		}
		fe.setGameStyle(loadSkin(rm, fe));   // every menu and prompt is drawn like the game's own dialogs when its art loads
		if (const char *t = getenv("JONES_TEST_RECONNECT")) {   // test: the reconnect screen with sample text (wait | bot | over)
			const std::string kind = t;
			Json v = Json::parse(std::string("{\"status\":\"") + (kind == "over" ? "done" : "active") + "\",\"my_seat\":1,\"turn_seat\":" + (kind == "wait" ? "1" : "0") +
				",\"standin_wait\":60,\"seats\":[{\"name\":\"Seat1\",\"avatar\":0,\"online\":true},{\"name\":\"Seat2\",\"avatar\":1,\"away_for\":18,\"standin\":" +
				(kind == "bot" ? "true" : "false") + "},{\"name\":\"Seat3\",\"avatar\":2,\"online\":true}]}");
			int r = reconnectOffer(fe, v, nullptr);
			LOGI("test reconnect screen: button %d", r);
		}
#ifdef JONES_TEST_BUILD
		if (getenv("JONES_TEST_FORFEIT")) {   // test: the game over screen of a take-a-turn game a forfeit ended (sample standings)
			std::vector<SdlFrontend::Standing> rows(2);
			rows[0].name = "SAM"; rows[0].winner = true; rows[0].pct[0] = 64; rows[0].pct[1] = 80; rows[0].pct[2] = 50; rows[0].pct[3] = 100;
			rows[1].name = "JOE"; rows[1].outOfTime = true;
			fe.gameOverScreen("SAM", 23, rows, "JOE");
		}
#endif
		if (!startScreensDone) {   // once per run, before the game: What's new after an update, then the offer of a newer version
			startScreensDone = true;
			if (updatedFrom || (hadConfig && cfg.lastSeen < JONES_BUILD)) {
				std::vector<ReleaseNotes> notes = savedNotes();
				if (notes.empty() && !updatesDisabled() && online.net.hasServer()) {
					for (int k = 0; k < 30 && !upd->done; k++) SDL_Delay(100);   // the background check has the notes
					std::lock_guard<std::mutex> g(upd->m);
					notes = upd->info.notes;
				}
				while (!notes.empty() && notes[0].version != JONES_VERSION && notes.size() > 1) notes.erase(notes.begin());   // start at this version
				if (!notes.empty() && notes[0].version == JONES_VERSION) updUi.whatsNew(notes);
				LOGI("what's new: %s (from build %d)", notes.empty() || notes[0].version != JONES_VERSION ? "no notes for this version" : "shown", updatedFrom);
			}
			// Then the offer of a newer version, if there is one (also after What's new: a copy put in by hand can be behind).
			if (!updatesDisabled() && online.net.hasServer()) {
				for (int k = 0; k < 20 && !upd->done; k++) SDL_Delay(100);   // a short wait: offline players are not held up
				UpdateInfo u = freshUpdate(false);
				if (u.newer()) updUi.offer(u, false);
			}
			if (cfg.lastSeen != JONES_BUILD) { cfg.lastSeen = JONES_BUILD; saveConfig(cfg); }
		}
		snd.selectSpeech(cfg.speech == "auto" ? (snd.speechImplemented("cdaudio") ? "cdaudio" : "dac-sb") : cfg.speech);
		std::string used = snd.selectMusic(cfg.music);
		LOGI("assets: logic=%s graphics=%s sound=%s speech=%s | music: %s | %s: %s", cfg.policy.logic ? "CD" : "floppy", cfg.policy.graphics ? "CD" : "floppy", cfg.policy.sound ? "CD" : "floppy", cfg.policy.speech ? "CD" : "floppy", used.c_str(),
		     used == "mt32" && !snd.mt32RomInUse().empty() ? "MT-32 ROM" : "soundfont", used == "mt32" && !snd.mt32RomInUse().empty() ? snd.mt32RomInUse().c_str() : snd.soundfontInUse().c_str());
		fprintf(stderr, "assets: logic=%s graphics=%s sound=%s speech=%s | music: %s | soundfont: %s\n",
		        cfg.policy.logic ? "CD" : "floppy", cfg.policy.graphics ? "CD" : "floppy", cfg.policy.sound ? "CD" : "floppy",
		        cfg.policy.speech ? "CD" : "floppy", used.c_str(), snd.soundfontInUse().c_str());
		fe.setTitle(std::string("Jones in the Fast Lane - ") + (cfg.policy.logic ? (cfg.policy.graphics + cfg.policy.sound + cfg.policy.speech == 3 ? "CD" : cfg.policy.graphics + cfg.policy.sound + cfg.policy.speech == 0 ? "CD game, floppy assets" : "CD game, mixed assets") : "floppy") + " | Esc settings, F11 fullscreen"
#ifdef JONES_TEST_BUILD
		            " | F10 record anything [TEST BUILD]"
#endif
		);
		snd.musicGain(cfg.volMusic); snd.sfxGain(cfg.volSfx); snd.speechGain(cfg.volSpeech);
		snd.setExternalClock(true);   // sound cues follow the game's clock (deterministic), the audio thread only renders
		fe.setTickHook([&snd, &fe, &online](int tick) {
			snd.advanceTo((uint32_t)tick);
			// A take-a-turn search keeps running on the server while you play something else: look every 15 s so a match is
			// announced as soon as it exists (the server pairs players the instant enough have joined).
			static uint64_t lastLook = 0;
			uint64_t now = SDL_GetTicks64();
			if (online.net.loggedIn() && online.match["state"].str() == "queued" && now - lastLook > 15000) {
				lastLook = now;
				NetReply m = online.net.matchStatus();
				if (m.ok && m.json["state"].str() == "matched") {
					online.match = m.json;
					showNotice(fe, "JONESNET", "Your game is ready!\nOpen Esc > JonesNet > Your match is ready.");
				}
			}
		});
		AudioOut audio;
		audio.open(&snd);

		const std::string assetKey = rm.layout() + ":" + std::to_string(rm.entries().size()) + ":" + std::to_string(cfg.policy.logic);
		std::shared_ptr<SaveService> saves;
#ifdef JONES_TEST_BUILD
		recSaves = &saves; recKey = &assetKey;
#endif
		std::unique_ptr<Graphics> gfx;
		std::unique_ptr<TurnPlay> turnPlay;
		std::unique_ptr<ChatLog> chat;   // online games: the game's chat feed
		int onlineGid = getenv("JONES_PLAY_GID") ? atoi(getenv("JONES_PLAY_GID")) : 0;   // test rig: go straight into this online game
		if (!onlineGid && cfg.liveGame && online.net.hasServer()) {   // the last live game this copy played: still on?
			const int gid = cfg.liveGame;
			if (!online.net.loggedIn() && !online.savedName.empty()) online.net.resume(online.savedName, online.savedToken);
			NetReply g = online.net.loggedIn() ? online.net.game(gid) : NetReply();
			if (g.ok && g.json["mode"].str() == "live" && g.json["my_seat"].num(-1) >= 0 &&
			    (g.json["status"].str() == "active" || g.json["status"].str() == "done")) {
				int r = reconnectOffer(fe, g.json, [&]() { return online.net.game(gid); });
				LOGI("reconnect screen, live game %d: %s", gid, r == 0 ? "reconnect" : r == 1 ? "not now" : "it has ended");
				if (r == 0) onlineGid = gid;
				if (r == 2) { cfg.liveGame = 0; saveConfig(cfg); }
			} else if (g.status == 404 || g.status == 403 || (g.ok && g.json["status"].str() != "active")) {
				LOGI("live game %d is gone or not ours (%d): no reconnect screen", gid, g.status);
				cfg.liveGame = 0; saveConfig(cfg);
			} else LOGI("live game %d: server not reached (%s): no reconnect screen", gid, g.message.c_str());
		}
		bool restart = false;
		std::function<void(int)> restartKeepingGame;   // rebuild for an asset change, saving the game first (set below)
		fe.setHotkeyHandler([&](int k) {
			LOGI("hotkey F%d", k);
			// Screens shown over the game stop its clock: fade the sound out while they are up instead of holding a note.
			struct SoundHold { SoundSystem &s; bool on; SoundHold(SoundSystem &s, bool on) : s(s), on(on) { if (on) s.hostPause(true); } ~SoundHold() { if (on) s.hostPause(false); } };
			SoundHold hold(snd, k != 4);   // F4 (skip a replayed move) shows nothing
			log::setContext("host menu / hotkey F" + std::to_string(k));
			if (k == 1) { if (turnPlay) turnPlay->showStats(); return; }
			if (k == 4) { if (turnPlay) turnPlay->skip(); return; }
			if (k == 2 && chat) {   // Enter in an online game: write a message to the other players
				std::string text;
				fe.setPromptLog([&]() { return chat ? chat->everything(44) : std::vector<std::string>(); });
				bool sent = fe.prompt("CHAT", "Message (200 characters at most)", text, false, 200);
				fe.setPromptLog(nullptr);
				if (sent && !text.empty()) {
					NetReply c = online.net.chat(chat->gid(), text);
					if (!c.ok) showNotice(fe, "CHAT", c.message);
				}
				return;
			}
			if (k == 3 && chat) {   // F2: everything said in this game, newest at the bottom
				for (bool again = true; again;) {
					again = false;
					std::vector<std::string> lines = chat->everything(44);
					fe.menu("CHAT LOG", [&](std::vector<MenuRow> &r) {
						r.clear();
						lines = chat->everything(44);
						if (lines.empty()) r.push_back({"Nobody has said anything yet.", "", false});
						for (auto &l : lines) r.push_back({l, "", false});
						r.push_back({"Write a message ...", "", true});
						r.push_back({"Close", "", true});
					}, [&](int row, int) {
						if (row == (int)std::max<size_t>(lines.size(), 1)) {
							std::string text;
							fe.setPromptLog([&]() { return chat ? chat->everything(44) : std::vector<std::string>(); });
				bool sent = fe.prompt("CHAT", "Message (200 characters at most)", text, false, 200);
				fe.setPromptLog(nullptr);
				if (sent && !text.empty()) {
								NetReply c = online.net.chat(chat->gid(), text);
								if (!c.ok) showNotice(fe, "CHAT", c.message);
							}
							again = true;
						}
						return true;
					});
				}
				chat->markRead();
				return;
			}
			if (k == 5) {   // quick swap: graphics, sound and speech data all floppy <-> all CD (the CD scripts stay)
				if (cfg.floppy.empty() || cfg.cd.empty()) { fe.setTitle("Jones in the Fast Lane - only one game build was given (use two folders to swap)"); return; }
				const int logicBefore = cfg.policy.logic;
				setAssets(cfg.policy, cfg.policy.graphics ? 0 : 1);
				saveConfig(cfg);
				restartKeepingGame(logicBefore);
				return;
			}
			if (k == 6) {
				bool changed = false;
				std::string loadPath;
				AssetPolicy before = cfg.policy;
				bool closeAll = false;   // set by actions that must leave the whole menu (save, load, restart)
				using Acts = std::vector<std::function<bool(int)>>;   // one action per row, in step with the rows
				auto item = [](std::vector<MenuRow> &r, Acts &acts, const std::string &label, const std::string &value, bool on, std::function<bool(int)> f) {
					r.push_back({label, value, on && f != nullptr}); acts.push_back(std::move(f));
				};
				// One page of settings; its rows are rebuilt after every action, and "Back" returns to the main list.
				auto page = [&](const char *title, std::function<void(std::vector<MenuRow> &, Acts &)> fill) {
					Acts acts;
					fe.menu(title, [&](std::vector<MenuRow> &r) {
						r.clear(); acts.clear();
						fill(r, acts);
						item(r, acts, "Back", "", true, [](int) { return true; });
					}, [&](int row, int delta) { return row >= 0 && row < (int)acts.size() && acts[row] ? acts[row](delta) : false; });
				};
				auto gamePage = [&](std::vector<MenuRow> &r, Acts &acts) {
					size_t nsaves = saves ? saves->list().size() : 0;
					item(r, acts, "Save game now", turnPlay ? "(not in online games)" : saves ? "" : "(not in game)", saves != nullptr && !turnPlay, [&](int) { LOGI("menu: save game now"); saves->requestSave("Manual save"); closeAll = true; return true; });
					item(r, acts, "Load game ...", std::to_string(nsaves) + " saved", nsaves > 0 && !turnPlay, [&](int) {
						loadPath = chooseSave(fe, saves->list());
						LOGI("menu: load game -> %s", loadPath.empty() ? "(cancelled)" : loadPath.c_str());
						closeAll = !loadPath.empty();
						return closeAll;
					});
				};
				auto assetsPage = [&](std::vector<MenuRow> &r, Acts &acts) {
					bool both = !cfg.floppy.empty() && !cfg.cd.empty();
					item(r, acts, "All from the floppy build", both ? "" : "(no floppy folder)", both, [&](int) { setAssets(cfg.policy, 0); changed = true; return false; });
					item(r, acts, "All from the CD build", both ? "" : "(no CD folder)", both, [&](int) { setAssets(cfg.policy, 1); changed = true; return false; });
					for (int i = 1; i < 4; i++)   // the scripts are always the CD build's when it is there
						item(r, acts, std::string("  ") + catName(i), catRef(cfg.policy, i) ? "CD" : "FLOPPY", both, [&, i](int) { int &v = catRef(cfg.policy, i); v = 1 - v; changed = true; return false; });
					item(r, acts, changed ? "Apply: restart the game now" : "Apply: restart the game", changed ? "ASSET CHANGE PENDING" : "", true, [&](int) { restart = true; closeAll = true; return true; });
				};
				auto soundPage = [&](std::vector<MenuRow> &r, Acts &acts) {
					// Solid, draggable meters: the menu hands the change in percent (arrows / A / D: 1, faster while held; a drag: the jump).
					auto vol = [&](const char *name, std::function<int()> get, std::function<void(int)> set) {
						item(r, acts, name, std::to_string(get()) + "%", true, [get, set](int d) { if (d) set(std::max(0, std::min(100, get() + d))); return false; });
						r.back().meter = get();
					};
					vol("Music volume", [&] { return snd.musicGain(); }, [&](int v) { snd.musicGain(v); cfg.volMusic = v; });
					vol("Effects volume", [&] { return snd.sfxGain(); }, [&](int v) { snd.sfxGain(v); cfg.volSfx = v; });
					vol("Speech volume", [&] { return snd.speechGain(); }, [&](int v) { snd.speechGain(v); cfg.volSpeech = v; });
					item(r, acts, "Music device", deviceName(snd, snd.musicKey()), true, [&](int d) { snd.selectMusic(nextDevice(snd, DeviceKind::Music, snd.musicKey(), d)); cfg.music = snd.musicKey(); return false; });
					item(r, acts, "Captions", !cfg.policy.speech ? "On (speech data is floppy)" : cfg.captions ? "On" : "Off", true, [&](int) { cfg.captions = !cfg.captions; return false; });
					item(r, acts, "Caption text", cfg.captionWords ? "As spoken (CD)" : "Floppy wording", true, [&](int) { cfg.captionWords = !cfg.captionWords; return false; });
					item(r, acts, "Speech device", deviceName(snd, snd.speechKey()), true, [&](int d) { snd.selectSpeech(nextDevice(snd, DeviceKind::Speech, snd.speechKey(), d)); cfg.speech = snd.speechKey(); return false; });
				};
				auto displayPage = [&](std::vector<MenuRow> &r, Acts &acts) {
					static const char *fn[] = {"Sharp", "CRT", "CRT strong"};
					item(r, acts, "Filter", fn[fe.crt()], true, [&](int d) { cfg.crt = ((fe.crt() + d) % 3 + 3) % 3; fe.setCrt(cfg.crt); return false; });
					item(r, acts, "Scale", fe.scale() ? std::to_string(fe.scale()) + "x" : std::string("Auto (") + std::to_string(fe.maxScale()) + "x max)", true, [&](int d) { fe.stepScale(d); cfg.dscale = fe.scale(); return false; });
					item(r, acts, "Smooth motion (60 fps)", cfg.smooth ? "On" : "Off", true, [&](int) { cfg.smooth = !cfg.smooth; if (gfx) gfx->smooth = cfg.smooth != 0; return false; });
					item(r, acts, "Pixel shape", fe.square() ? "Square" : "TV 4:3", true, [&](int) { fe.setSquare(!fe.square()); cfg.square = fe.square(); return false; });
				};
				std::string updStatus;
				auto updatesPage = [&](std::vector<MenuRow> &r, Acts &acts) {
					r.push_back({"This is version " JONES_VERSION, "", false}); acts.push_back(nullptr);
					if (!updStatus.empty()) { r.push_back({updStatus, "", false}); acts.push_back(nullptr); }
					item(r, acts, "Check for updates", updatesDisabled() ? "(turned off)" : "", !updatesDisabled() && online.net.hasServer(), [&](int) {
						{ std::lock_guard<std::mutex> g(upd->m); upd->done = false; }
						UpdateInfo u = freshUpdate(true);
						if (!u.ok) updStatus = "Could not ask the server: " + u.error;
						else if (u.newer()) { updStatus.clear(); updUi.offer(u, u.required()); }
						else updStatus = "You have the newest version.";
						return false;
					});
					item(r, acts, "What's new", "", true, [&](int) {
						std::vector<ReleaseNotes> notes = savedNotes();
						if (notes.empty()) notes = freshUpdate(online.net.hasServer() && !updatesDisabled()).notes;
						while (notes.size() > 1 && notes[0].version != JONES_VERSION) notes.erase(notes.begin());
						updUi.whatsNew(notes);
						return false;
					});
				};
				bool quitNow = false;
				Acts mainActs;
				fe.menu("SETTINGS", [&](std::vector<MenuRow> &r) {
					r.clear(); mainActs.clear();
					item(r, mainActs, "Game", "save / load", true, [&](int) { page("GAME", gamePage); return closeAll; });
					item(r, mainActs, "Assets", changed ? "change pending" : "floppy / CD", true, [&](int) { page("ASSETS", assetsPage); return closeAll; });
					item(r, mainActs, "Sound", "volume / devices", true, [&](int) { page("SOUND", soundPage); return closeAll; });
					item(r, mainActs, "Display", "filter / scale / motion", true, [&](int) { page("DISPLAY", displayPage); return closeAll; });
					item(r, mainActs, "Online", online.net.loggedIn() ? "signed in as " + online.net.name() : "accounts / games / chat", true, [&](int) {
						if (!updatesDisabled() && online.net.hasServer()) {   // online play needs the current version
							UpdateInfo u = freshUpdate(true);
							if (u.required() && u.newer()) { updUi.offer(u, true); return false; }
						}
						onlineMenu(fe, online, [&]() { cfg.netName = online.savedName; cfg.netToken = online.savedToken; cfg.server = online.net.baseUrl(); saveConfig(cfg); });
						if (online.net.updateRequired() && !updatesDisabled()) {   // the server turned this version away while the menu was open
							UpdateInfo u = freshUpdate(true);
							if (u.newer()) updUi.offer(u, true);
						}
						if (online.playGid) { closeAll = true; return true; }
						return false;
					});
					{
						UpdateInfo u = freshUpdate(false);
						item(r, mainActs, "Updates", u.newer() ? "version " + u.version + " is ready" : "version " JONES_VERSION, true, [&](int) { page("UPDATES", updatesPage); return closeAll; });
					}
					item(r, mainActs, "Exit game", turnPlay ? "your turn is saved" : "", true, [&](int) { quitNow = true; closeAll = true; return true; });
					item(r, mainActs, "Close", "", true, [](int) { return true; });
				}, [&](int row, int delta) { return row >= 0 && row < (int)mainActs.size() && mainActs[row] ? mainActs[row](delta) : false; });
				saveConfig(cfg);
				bool diff = before.logic != cfg.policy.logic || before.graphics != cfg.policy.graphics || before.sound != cfg.policy.sound || before.speech != cfg.policy.speech;
				LOGI("settings menu closed (load=%s restart=%d)", loadPath.c_str(), (int)restart);
				log::setContext("game");
				if (quitNow) { LOGI("exit chosen in the settings menu"); throw QuitRequested(); }
				if (online.playGid) { int g = online.playGid; online.playGid = 0; throw PlayOnline{g}; }
				if (!loadPath.empty()) throw RestoreRequested{loadPath};
				if (diff) { restartKeepingGame(before.logic); return; }   // asset changes rebuild the game: saved first, then restored
				if (restart) throw RestartRequested();
				return;
			}
			if (k == 9) { cfg.crt = (fe.crt() + 1) % 3; fe.setCrt(cfg.crt); saveConfig(cfg); return; }
			if (k == 7) { cfg.speech = nextDevice(snd, DeviceKind::Speech, snd.speechKey(), 1); snd.selectSpeech(cfg.speech); fe.setTitle("Jones in the Fast Lane - speech: " + deviceName(snd, cfg.speech)); saveConfig(cfg); }
			if (k == 8) { cfg.music = nextDevice(snd, DeviceKind::Music, snd.musicKey(), 1); snd.selectMusic(cfg.music); fe.setTitle("Jones in the Fast Lane - music: " + deviceName(snd, cfg.music)); saveConfig(cfg); }
		});

		// Everything game-related is rebuilt when a saved game is restored (the VM cannot resume a half-run call chain).
		std::unique_ptr<Vm> vm;
		fe.setWheelScrolls([&]() {   // the Statistics screen (inventories) is the game's scrolling list
			Obj *o = !vm || vm->global(502).isZero() ? nullptr : vm->objectAt(vm->global(502));
			return o && o->props.size() > 3 && vm->readString(o->props[3]) == "inventories";
		});
		fe.setCtlStatus([&]() {   // test control channel: the game's state in one line (globals only: no calls into the game)
			std::string st = "game=" + std::string(vm ? "1" : "0");
			if (vm) {
				std::string dialog = "-";
				if (Obj *o = vm->global(502).isZero() ? nullptr : vm->objectAt(vm->global(502))) if (o->props.size() > 3) dialog = vm->readString(o->props[3]);
				st += " week=" + std::to_string(vm->global(372).s()) + " dialog=" + dialog + " setupseat=" + std::to_string(vm->global(507).s()) +
				      " player=" + (vm->global(302).isZero() ? std::string("none") : std::to_string(vm->global(302).seg) + ":" + std::to_string(vm->global(302).off));
			}
			st += snd.speechActive() ? " talking=1" : " talking=0";   // a spoken line is playing (bots wait for it)
			if (turnPlay) st += " " + turnPlay->ctlStatus();
			else if (vm && getenv("JONES_STATUS_PLAYER")) st += playerStatus(vm.get());   // offline: the active player too (debugging)
			if (vm && getenv("JONES_STATUS_PLAYER")) {   // debugging: kernel functions the game called that do not exist here (each a no-op)
				std::string k;
				for (auto &l : vm->stubLog()) { std::string n = l.substr(0, l.find('(')); if (k.find("," + n + ",") == std::string::npos) k += "," + n + ","; }
				st += " stubs=" + (k.empty() ? std::string("-") : k);
			}
			if (vm && getenv("JONES_TRACE")) {   // debugging: touch $JONES_TRACE.on, then a status call traces the next JONES_TRACE_N (300000) VM instructions to $JONES_TRACE
				std::string on = std::string(getenv("JONES_TRACE")) + ".on";
				if (FILE *t = fopen(on.c_str(), "r")) {
					fclose(t); remove(on.c_str());
					auto f = std::make_shared<FILE *>(fopen(getenv("JONES_TRACE"), "w"));
					auto left = std::make_shared<long>(getenv("JONES_TRACE_N") ? atol(getenv("JONES_TRACE_N")) : 300000);
					vm->setTrace([f, left](const std::string &line) {
						if (*f) fprintf(*f, "%s\n", line.c_str());
						if (--*left == 0 && *f) { fclose(*f); *f = nullptr; }   // (the hook stays: it cannot remove itself while it runs)
					});
					st += " trace=on";
				}
			}
			return st;
		});
		// An asset change rebuilds everything. A local game under way is saved first, at the next point a save can be
		// taken (the top of the game loop, as the weekly autosave), and the rebuilt game goes on from it.
		restartKeepingGame = [&](int logicBefore) {
			const bool inGame = vm && saves && !turnPlay && !vm->global(302).isZero()   /* the first player (kGlobalPlayer1): a game is set up */;
			if (!inGame) throw RestartRequested();
			LOGI("asset change: saving the game first");
			saves->requestSave("Before changing game files", true);
			saves->afterSave = [logicBefore](const std::string &path) { throw RestartRequested{path, logicBefore}; };
		};
		auto build = [&]() {
#ifdef JONES_TEST_BUILD
			recorder.interrupt();   // a rebuilt game (restore, restart) can't continue a recording
#endif
			if (turnPlay) { turnPlay->detach(); turnPlay.reset(); }
			fe.setPeek(nullptr); fe.setHostButton(0, 0, 0, 0, nullptr, nullptr, nullptr);
			fe.setChatSend(nullptr); chat.reset(); fe.chatKeys(false);
			fe.setPollHook(nullptr); fe.setInputSource(nullptr); fe.setTurbo(false);
			snd.reset();   // a fresh game starts with no sounds and its clock at zero
			snd.silentLines = true;
			snd.cdLineLengths = false;
			gfx.reset();   // the old Graphics must go first: its destructor clears the frontend's pointer-refresh hook the new one sets
			gfx = std::make_unique<Graphics>(rm);
			gfx->setFrontend(&fe);
			gfx->smooth = cfg.smooth != 0;
			fe.removalKey(nullptr);
			fe.gameMenu(true);                         // local games: the F-keys and Ctrl shortcuts belong to the game's own menu bar (Esc stays the host's settings menu)
			vm = std::make_unique<Vm>(rm);
			vm->compatRev = JONES_REPLAY_REV;   // local games: the newest rules (online games set their own below)
			fe.joystick(true);
			vm->setStubMissing(true);   // until every kernel exists, unimplemented ones are no-ops
			vm->boot();
			registerKernels(*vm);
			registerGraphicsKernels(*vm, *gfx);
			registerSoundKernels(*vm, snd);
			saves = registerSaveKernels(*vm, *gfx, assetKey);
			registerRules(*vm, *gfx);
		registerDeterminism(*vm, *gfx);
			// A new local game draws fresh luck, as the original seeded its Random from the PC clock. A restored save
			// brings its own generator state, and online games reseed with the game's seed below.
			vm->seedRandom((uint32_t)std::random_device{}() ^ (uint32_t)std::chrono::system_clock::now().time_since_epoch().count());
			gfx->notice = [&](const std::string &m) { showNotice(fe, "HOUSE RULE", m); };
			gfx->caption = [&]() {   // the CD's spoken lines as text (Settings > Sound > Captions), in the game's bubble
				// With floppy speech data the lines are silent: their text is always shown, as the floppy printed it.
				if (fe.peeking()) return Graphics::CaptionInfo();   // a look at the game during another player's turn: their lines are not on it
				return cfg.captions || !cfg.policy.speech ? captionNow(captions, snd, *vm, cfg.captionWords != 0) : Graphics::CaptionInfo();
			};
			saves->chooser = [&](const std::vector<SaveInfo> &l) { return chooseSave(fe, l); };
		};
		std::string restoreFile;
		bool carried = false;             // restoreFile is the game saved for an asset change
		if (!carrySave.empty()) {
			if (carryLogic == cfg.policy.logic) { restoreFile = carrySave; carried = true; LOGI("going on with the game saved before the asset change: %s", carrySave.c_str()); }
			else LOGI("the scripts changed (logic %s): the game saved before the change stays in the list for that setting", cfg.policy.logic ? "CD" : "floppy");
			carrySave.clear(); carryLogic = -1;
		}
		bool restarting = false;          // the game asked for RestartGame
		std::vector<uint8_t> restartSegment;
		try {
			for (bool run = true; run;) {
				run = false;
				build();
				if (restarting) { vm->restarting = true; vm->memorySegment = restartSegment; restarting = false; }
				log::setContext(restoreFile.empty() ? "game running" : "restoring " + restoreFile);
				try {
					if (onlineGid) {
						int gid = onlineGid;
						if (!online.net.loggedIn() && !online.savedName.empty()) online.net.resume(online.savedName, online.savedToken);
						NetReply g = online.net.game(gid);
						if (!g.ok) { showNotice(fe, "ONLINE", "Could not open game " + std::to_string(gid) + ":\n" + g.message); onlineGid = 0; run = true; continue; }
						std::vector<std::string> names;
						for (size_t i = 0; i < g.json["seats"].size(); i++) { std::string n = g.json["seats"][i]["name"].str(); for (auto &c : n) c = (char)toupper((unsigned char)c); names.push_back(n); }
						int mySeat = g.json["my_seat"].num(-1);
						const int rev = g.json["replay_rev"].num(1);
						if (rev > JONES_REPLAY_REV) { showNotice(fe, "ONLINE", "This game was started with a newer version of Jones.\nUpdate (Esc > Updates) to play it."); onlineGid = 0; run = true; continue; }
						vm->compatRev = getenv("JONES_VERIFY_REPLAY") && getenv("JONES_FORCE_RULES") ? atoi(getenv("JONES_FORCE_RULES")) : rev;   // the game keeps the rules it was started with (replay check only: JONES_FORCE_RULES tries other rules on it)
						fe.joystick(rev >= 4);   // gamepad events are logged with a type older clients cannot read
						LOGI("online %d: replay rules %d (this build knows up to %d)", gid, rev, JONES_REPLAY_REV);
						if (g.json["mode"].str() == "live") online.net.handshake(gid);   // a fresh play token for this session (the lobby may have been skipped)
						if (mySeat < 0 || (g.json["status"].str() != "active" && g.json["status"].str() != "done")) { showNotice(fe, "ONLINE", "This game cannot be played from here yet."); onlineGid = 0; run = true; continue; }
						gfx->houseRules = true;
						snd.silentLines = false;   // every client must replay the same waits: no silent lines (they depend on the speech data setting)
						snd.cdLineLengths = true;   // and every line lasts its CD length, whatever the speech output or disc image
						saves->disabled = true;   // online games leave no save files
						gfx->playerLabel = [names](int p) { return p >= 1 && p <= (int)names.size() ? names[p - 1] : "PLAYER " + std::to_string(p); };
						// Every client starts the same timeline. From replay rules 8 its seed is the one the server picked at
						// random when the game was made (the game id was guessable); older games keep the id-based seed, and so
						// does a game made before the server had seeds (it reads 0 there: it must not change seed mid-game).
						const Json &sj = g.json["seed"];
						if (rev >= 8 && sj.type == Json::Num && sj.n >= 1) {
							const uint32_t seed = (uint32_t)(uint64_t)sj.n;
							vm->seedRandom(seed);
							gfx->timeBase = 1700000000LL + (long long)(seed % (3650u * 86400u));   // a start time within ten years
						} else {
							vm->seedRandom(0x4a6f6e00u + (uint32_t)gid);
							gfx->timeBase = 1700000000LL + (long long)gid * 3600;
						}
						TurnPlay::Hooks hk;
						hk.mute = [&](bool m) { snd.musicGain(m ? 0 : cfg.volMusic); snd.sfxGain(m ? 0 : cfg.volSfx); snd.speechGain(m ? 0 : cfg.volSpeech); };
						hk.speaking = [&]() { return snd.speechPosition() >= 0; };
						chat = std::make_unique<ChatLog>(online.net, gid, mySeat);
						chat->start();
						hk.chatDuring = [&](int seq) { return chat ? chat->during(seq, 44) : std::vector<std::string>(); };
						auto shownToast = std::make_shared<std::string>();
						auto forceRedraw = std::make_shared<bool>(false);
						hk.redraw = [forceRedraw]() { *forceRedraw = true; };
						fe.setChatSend([&](const std::string &t) { if (chat) chat->send(t); });   // Enter opens the chat box over the game
						// The line along the bottom of the picture: who the game is held for, else a chat message that just came
						// (our own too), else a message that could not be sent.
						auto noticeLine = [&]() -> std::string {
							if (turnPlay) { std::string n = turnPlay->noticeLine(); if (!n.empty()) return n; }
							std::string t = chat ? chat->toast() : std::string();
							if (t.empty() && chat) t = chat->sendError();
							return t;
						};
						// What the picture shows on top of the game: changes here make a still screen draw again.
						auto overlayKey = [&, noticeLine]() -> std::string {
							const SdlFrontend::ChatBox &cb = fe.chatBox();
							if (!cb.open) return noticeLine();
							return "chat|" + cb.text + "|" + std::to_string(cb.scroll) + "|" + std::to_string(chat ? chat->count() : 0) + "|" +
							       std::to_string((ChatLog::nowMs() / 500) % 2);
						};
						hk.present = [&]() { gfx->present(); };
						gfx->needsRedraw = [&, shownToast, forceRedraw, overlayKey]() {   // a still screen would never get the notice drawn (or taken away again)
							if (*forceRedraw) { *forceRedraw = false; return true; }
							std::string t = overlayKey();
							if (t == *shownToast) return false;
							*shownToast = t; return true;
						};
						gfx->toast = [&, noticeLine](uint8_t *f) {   // the open chat box, else the notice line: drawn as the game's own panels
							const Font *fn = gfx->font(0);
							const int lh = (fn ? fn->height : 8) + 1;
							// The goal panel's colours (black outline, light rim, blue body; light blue title plate with dark
							// blue lettering), matched to whatever palette the game has loaded now.
							auto nearest = [&](int r, int g, int b) {
								int best = 1 << 30; uint8_t c = 0;
								for (int i = 0; i < 256; i++) {
									int dr = gfx->pal.r[i] - r, dg = gfx->pal.g[i] - g, db = gfx->pal.b[i] - b, d = dr * dr + dg * dg + db * db;
									if (d < best) { best = d; c = (uint8_t)i; }
								}
								return c;
							};
							const uint8_t ink = nearest(0, 0, 0), body = nearest(112, 136, 224), rim = nearest(152, 184, 224),
							              plate = nearest(192, 216, 248), plateInk = nearest(64, 88, 144), nameInk = nearest(255, 255, 255);
							auto box = [&](int l, int t, int r, int b, uint8_t c) {   // filled, right/bottom exclusive
								for (int y = std::max(0, t); y < std::min(200, b); y++) for (int x = std::max(0, l); x < std::min(320, r); x++) f[(size_t)y * 320 + x] = c;
							};
							auto panel = [&](int l, int t, int r, int b) {   // black outline, a light rim along the top and left, blue body
								box(l, t, r, b, ink);
								box(l + 1, t + 1, r - 1, b - 1, body);
								box(l + 1, t + 1, r - 1, t + 2, rim);
								box(l + 1, t + 1, l + 2, b - 1, rim);
							};
							auto arrow = [&](int cx, int y, bool up) {   // a small solid triangle, 4 rows
								for (int i = 0; i < 4; i++) { int row = up ? y + i : y + 3 - i; box(cx - i, row, cx + i + 1, row + 1, ink); }
							};
							const int L = 2, R = 318, textL = L + 6, textW = R - 6 - 10 - textL;
							const SdlFrontend::ChatBox &cb = fe.chatBox();
							if (cb.open) {
								const int rows = 6;
								std::vector<std::string> lines;
								std::vector<size_t> nameLen;   // the speaker's name and colon at the start of a message's first line
								if (chat) for (const ChatLog::Line &c : chat->all()) {
									bool firstLine = true;
									for (const std::string &l : gfx->wrapText(c.name + ": " + c.text, textW, 0)) {
										lines.push_back(l);
										nameLen.push_back(firstLine ? std::min(l.size(), c.name.size() + 1) : 0);
										firstLine = false;
									}
								}
								const int maxScroll = std::max(0, (int)lines.size() - rows);
								fe.clampChatScroll(maxScroll);
								const int scroll = fe.chatBox().scroll;
								// From the bottom up: the typing field, the conversation, the title plate.
								const int B = 198, fieldH = lh + 4, bodyH = rows * lh + 6, plateH = lh + 5;
								const int fieldT = B - 5 - fieldH, bodyT = B - 3 - fieldH - 3 - bodyH + 3, plateT = bodyT - plateH + 1;
								box(L, plateT, R, B, ink);                                  // one outline round it all
								box(L + 1, plateT + 1, R - 1, plateT + plateH - 1, plate);  // title plate
								const std::string title = "Chat";
								gfx->drawTextInto(f, title, (320 - gfx->textWidth(title, 0)) / 2, plateT + 3, plateInk, 0);
								panel(L, plateT + plateH - 1, R, B);
								if (lines.empty()) gfx->drawTextInto(f, "Nobody has said anything yet.", textL, bodyT + 3, ink, 0);
								const int first = std::max(0, (int)lines.size() - rows - scroll);
								for (int i = 0; i < rows && first + i < (int)lines.size(); i++) {
									const size_t k = (size_t)(first + i);
									gfx->drawTextInto(f, lines[k], textL, bodyT + 3 + i * lh, ink, 0);
									if (nameLen[k]) gfx->drawTextInto(f, lines[k].substr(0, nameLen[k]), textL, bodyT + 3 + i * lh, nameInk, 0);   // the name over itself, in white
								}
								if (scroll < maxScroll) arrow(R - 9, bodyT + 3, true);
								if (scroll > 0) arrow(R - 9, bodyT + 3 + rows * lh - 6, false);
								box(L + 4, fieldT, R - 4, fieldT + fieldH, ink);            // the typing field: a light plate in a black frame
								box(L + 5, fieldT + 1, R - 5, fieldT + fieldH - 1, plate);
								std::string typed = cb.text;
								const std::string cursor = (ChatLog::nowMs() / 500) % 2 ? "" : "_";
								while (!typed.empty() && gfx->textWidth(typed + "_", 0) > R - 4 - 4 - textL) typed.erase(0, 1);   // the end of a long line stays in view
								gfx->drawTextInto(f, typed + cursor, textL, fieldT + 2, ink, 0);
								return;
							}
							std::string t = noticeLine();
							if (t.empty()) return;
							std::vector<std::string> lines = gfx->wrapText(t, R - 6 - textL, 0);
							if (lines.size() > 2) { lines.resize(2); lines[1] += "~"; }
							const int B = 198, T = B - (int)lines.size() * lh - 5;
							panel(L, T, R, B);
							for (size_t i = 0; i < lines.size(); i++) gfx->drawTextInto(f, lines[i], textL, T + 3 + (int)i * lh, ink, 0);
						};
						hk.notice = [&](const std::string &m) { showNotice(fe, "ONLINE", m); };
						hk.watchAll = online.watchAll; online.watchAll = false;
						hk.live = g.json["mode"].str() == "live";
						if (hk.live && g.json["status"].str() == "active" && cfg.liveGame != gid) { cfg.liveGame = gid; saveConfig(cfg); }
						hk.avatars = seatAvatars(g.json["seats"]);
						turnPlay = std::make_unique<TurnPlay>(fe, online.net, gid, mySeat, names, hk);
						turnPlay->attach(*vm);
						fe.captureF1(true);
						fe.chatKeys(true);   // Enter writes a chat message, F2 shows the log
						fe.gameMenu(false);   // online: the input log cannot hold a modal menu; Esc and the F-keys stay the host's
						gfx->barAllowed = [&]() { return turnPlay && turnPlay->live(); };
						gfx->removalTurn = [&]() { return turnPlay && turnPlay->removalTurn(); };
						fe.removalKey([&]() { return turnPlay && turnPlay->removalTurn(); });
						gfx->soundHold = [&](bool on) { snd.hostPause(on); };
						gfx->barAction = [&](int code) {   // the game's menu bar, online: only host screens, never anything the input log would have to hold
							if (code == 257) showNotice(fe, "ABOUT", "Jones in the Fast Lane\nan SCI interpreter port with online play");
							else if (code == 258) showNotice(fe, "HELP", "Enter: chat (Enter sends, Esc closes, wheel scrolls back)\nF2: chat log   F1: goals and stats   Tab: skip the move being watched\nMiddle mouse or F6: goal meter (DETAILS: everyone's goals and stats)   right mouse or F4: statistics\nEsc: settings   top edge: this menu bar");
							else if (code == 773) fe.hotkey(6);
							else if (code == 1025 || code == 1026) { if (turnPlay) turnPlay->showStats(); }
						};
						// The game's own goal meter gets a DETAILS button beside its DONE: everyone's goals and stats (F1's screens).
						// It is drawn by the host in the game's button art (view 250) and acts as the game's buttons do.
						auto details = std::make_shared<DetailsButton>();
						gfx->hostButtons = [&, details](uint8_t *frame) {
							if (!vm || !turnPlay || !onGoalMeter(*vm)) return;
							if (!details->built && !details->build(*gfx)) return;
							details->draw(frame, fe.hostButtonHeld());
						};
						fe.setHostButton(DetailsButton::kX, DetailsButton::kY, DetailsButton::kW, DetailsButton::kH,
							[&]() { return vm && turnPlay && onGoalMeter(*vm); },
							[&]() { snd.playClick(); fe.hotkey(1); },
							[&]() { if (gfx) gfx->dirty = true; });
						clickSound(snd);
						// Middle / right button during another player's turn: the game's own goal meter / statistics, as they are
						// in the game being watched, for a look that leaves no trace. The game, its screen and its clock are put
						// back exactly as they were, and nothing is recorded or sent.
						fe.setPeek([&](int k) {
							if (!vm || !turnPlay || vm->global(302).isZero()) return;
							LOGI("online: a look at the %s during another player's turn", k == 1 ? "goal meter" : "statistics");
							const std::vector<uint8_t> state = vm->saveState();
							const size_t scripts = vm->scriptCount();
							const Graphics::Snap screen = gfx->snap();
							SdlFrontend::PeekSave ps;
							fe.beginPeek(ps);
							snd.frozen = true;
							snd.hostPause(true);   // the other player's music and speech wait, as under the host's own screens (the click still sounds)
							auto undo = [&]() {
								snd.hostPause(false);
								snd.frozen = false;
								vm->truncateScripts(scripts);
								std::string err;
								if (!vm->loadState(state, &err)) LOGE("online: could not put the game back after a look: %s", err.c_str());
								gfx->restore(screen);
								fe.endPeek(ps);
								gfx->present();
							};
							const long polls0 = fe.polls();
							try {
								ScriptRT *menu = vm->gameLoadScript(997);
								if (menu->locals.size() > 1) menu->locals[1] = vm->global(38);   // Menu's handleEvent keeps the bubble window here first
								vm->callExport(997, k == 1 ? 2 : 1);
							} catch (const VmError &e) {
								LOGE("online: the look failed: %s", e.what());
							} catch (...) { undo(); throw; }
							const bool shown = fe.polls() - polls0 > 5;   // the screen waited for the player (not refused at this moment)
							undo();
							// The game allows its screens only when its menu would (not under a clerk's line or the turn's banner):
							// rather than nothing, everyone's goals and stats.
							if (!shown) { LOGI("online: the game has its screens closed now: goals and stats instead"); fe.hotkey(1); }
						});
						vm->send(vm->gameObject(), "play");
					}
					else if (restoreFile.empty()) { vm->send(vm->gameObject(), "play"); }
					else {
						std::string err;
						snd.stopAll();
						std::string f = restoreFile;
						restoreFile.clear();
						LOGI("restoring %s", f.c_str());
						if (!resumeFromSave(*vm, f, &err)) {
							LOGE("could not restore: %s", err.c_str());
							if (carried) { carried = false; run = true; continue; }   // the asset change's save didn't fit: a fresh game instead
							fprintf(stderr, "Could not restore: %s\n", err.c_str()); return 1;
						}
						carried = false;
						LOGI("restored game ended");
					}
				} catch (const RestartGameRequested &) {
					LOGI("the game restarts itself (%zu bytes kept)", vm->memorySegment.size());
					restartSegment = vm->memorySegment;
					restarting = true;
					restoreFile.clear();
					onlineGid = 0;   // a restart is always a fresh local game
					run = true;
				} catch (const RestoreRequested &r) {
					LOGI("restore requested: %s", r.file.c_str());
					restoreFile = r.file;
					onlineGid = 0;
					run = true;
				} catch (const PlayOnline &p) {
					LOGI("online game %d requested", p.gid);
					onlineGid = p.gid;
					restoreFile.clear();
					run = true;
				} catch (const OnlineRejoin &) {
					LOGI("online game %d: loading it again", onlineGid);
					restoreFile.clear();
					run = true;   // onlineGid kept
				} catch (const OnlineLeave &) {
					LOGI("left the online game");
					if (cfg.liveGame && cfg.liveGame == onlineGid) {   // a finished live game is not offered again
						NetReply g = online.net.game(onlineGid);
						if (g.ok && g.json["status"].str() == "done") { cfg.liveGame = 0; saveConfig(cfg); }
					}
					onlineGid = 0;
					run = true;
				}
			}
		} catch (const QuitRequested &) {
			LOGI("quit");
		} catch (const RestartRequested &r) {
			LOGI("restart with new asset settings%s%s", r.file.empty() ? "" : "; game saved as ", r.file.c_str());
			carrySave = r.file; carryLogic = r.logic;
			again = true;
		} catch (const VmError &e) {
			LOGE("VM error: %s | context: %s", e.what(), log::context().c_str());
			fprintf(stderr, "VM error: %s\n", e.what());
			return 1;
		}
		if (turnPlay) { turnPlay->detach(); turnPlay.reset(); }
		fe.setChatSend(nullptr);
		chat.reset();
		fe.captureF1(false);
		fe.setHotkeyHandler(nullptr);
		fe.setCtlStatus(nullptr);
		fe.setWheelScrolls(nullptr);
		fe.setTickHook(nullptr);
#ifdef JONES_TEST_BUILD
		recorder.interrupt();
		recSaves = nullptr; recKey = nullptr;
#endif
	}
	return 0;
}
