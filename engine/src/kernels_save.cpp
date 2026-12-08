// SaveGame / RestoreGame / GetSaveFiles / CheckSaveGame: unlimited saved games.
//
// The VM runs scripts on the C++ stack, so a save cannot capture a half-finished call chain. Instead a
// save only records a request; the snapshot is written the next time the game loop reaches its top level
// (the Wait call in Game.play), when no dialog or other nested code is running. Restoring unwinds to the
// host with RestoreRequested; the host rebuilds the VM, loads the snapshot, and resumeFromSave() redraws
// the screen with Game.replay and re-enters the main loop.
//
// Files live in ./saves, one new file per save (jones_NNNNNN.sav), so nothing is ever overwritten.
#include "graphics.h"
#include "kernels.h"
#include "log.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <memory>
#include <sys/stat.h>

namespace jones {
namespace {

const char kFileMagic[8] = {'J', 'O', 'N', 'E', 'S', 'S', 'G', '2'};
const int kGlobalWeek = 372;   // the game's "Week #" counter
const int kGlobalDetail = 534; // graphic detail level: 0 full .. 3 lowest
const int kGlobalSpeedTest = 567; // set (1..3) once the opening speed test has finished
const int kGlobalScreen = 502; // the sub-screen object currently open (employment office, bank, ...), 0 on the board
const int kGlobalPlayer1 = 302; // the first player's object; zero until a game has been set up

bool readFile(const std::string &path, std::vector<uint8_t> &out) {
	FILE *f = fopen(path.c_str(), "rb");
	if (!f) return false;
	uint8_t buf[65536];
	size_t n;
	out.clear();
	while ((n = fread(buf, 1, sizeof buf, f)) > 0) out.insert(out.end(), buf, buf + n);
	fclose(f);
	return true;
}

struct Header { std::string key, desc; long long time = 0; int week = 0; size_t bodyAt = 0; };

bool readHeader(const std::vector<uint8_t> &d, Header &h) {
	if (d.size() < 12 || memcmp(d.data(), kFileMagic, 8) != 0) return false;
	size_t p = 8;
	auto str = [&](std::string &s) {
		if (p + 2 > d.size()) return false;
		size_t n = d[p] | (d[p + 1] << 8);
		p += 2;
		if (p + n > d.size()) return false;
		s.assign((const char *)&d[p], n);
		p += n;
		return true;
	};
	if (!str(h.key) || !str(h.desc) || p + 10 > d.size()) return false;
	for (int i = 7; i >= 0; i--) h.time = (h.time << 8) | d[p + (size_t)i];
	h.week = d[p + 8] | (d[p + 9] << 8);
	h.bodyAt = p + 10;
	return true;
}

void makeSavesDir() {
#ifdef _WIN32
	mkdir("saves");
#else
	mkdir("saves", 0777);
#endif
}

std::string stamp(long long t) {
	char b[32];
	std::time_t tt = (std::time_t)t;
	std::strftime(b, sizeof b, "%Y-%m-%d %H:%M", std::localtime(&tt));
	return b;
}

int nextId() {
	int best = 0;
	if (DIR *d = opendir("saves")) {
		while (dirent *e = readdir(d)) {
			int id;
			if (sscanf(e->d_name, "jones_%d.sav", &id) == 1) best = std::max(best, id);
		}
		closedir(d);
	}
	return best + 1;
}

std::string writeSave(Vm &v, SaveService &svc, const std::string &desc, int week) {
	makeSavesDir();
	char name[64];
	snprintf(name, sizeof name, "saves/jones_%06d.sav", nextId());
	std::vector<uint8_t> out(kFileMagic, kFileMagic + 8);
	for (const std::string *s : {(const std::string *)&svc.key, &desc}) {
		out.push_back(s->size() & 255); out.push_back((s->size() >> 8) & 255);
		out.insert(out.end(), s->begin(), s->end());
	}
	long long t = (long long)std::time(nullptr);
	for (int i = 0; i < 8; i++) out.push_back((t >> (8 * i)) & 255);
	out.push_back(week & 255); out.push_back((week >> 8) & 255);
	std::vector<uint8_t> body = v.saveState();
	out.insert(out.end(), body.begin(), body.end());
	std::string tmp = std::string(name) + ".tmp";
	FILE *f = fopen(tmp.c_str(), "wb");
	if (!f) { LOGE("save: cannot create %s", tmp.c_str()); return ""; }
	bool ok = fwrite(out.data(), 1, out.size(), f) == out.size();
	fclose(f);
	if (ok) { rename(tmp.c_str(), name); LOGI("saved %s (%zu bytes, week %d, '%s')", name, out.size(), week, desc.c_str()); return name; }
	remove(tmp.c_str());
	LOGE("save: write failed for %s", name);
	return "";
}

} // namespace

std::vector<SaveInfo> SaveService::list() const {
	std::vector<SaveInfo> out;
	if (DIR *d = opendir("saves")) {
		while (dirent *e = readdir(d)) {
			int id;
			if (sscanf(e->d_name, "jones_%d.sav", &id) != 1) continue;
			std::string path = std::string("saves/") + e->d_name;
			std::vector<uint8_t> data;
			Header h;
			if (!readFile(path, data) || !readHeader(data, h) || h.key != key) continue;
			out.push_back({path, h.desc, h.time, h.week});
		}
		closedir(d);
	}
	std::sort(out.begin(), out.end(), [](const SaveInfo &a, const SaveInfo &b) { return a.time != b.time ? a.time > b.time : a.path > b.path; });
	return out;
}

std::shared_ptr<SaveService> registerSaveKernels(Vm &vm, Graphics &gfx, const std::string &assetKey) {
	auto svc = std::make_shared<SaveService>();
	svc->key = assetKey;
	svc->cdLogic = assetKey.size() > 2 && assetKey.compare(assetKey.size() - 2, 2, ":1") == 0;   // key ends with the logic set (1 = CD)

	// Snapshots are taken only at the top of the game loop. A new week also saves automatically.
	gfx.waitHook = [svc, G = &gfx](Vm &v) {
		// The CD game times its opening screen on how many frames fit in one second and, below 100, drops to the
		// lowest graphic detail (no shop pictures or talking heads). Frames are paced to the game clock here, so
		// that measurement always reads "slow"; any machine that runs this engine can show full detail.
		if (svc->cdLogic && !svc->detailFixed && v.global(kGlobalSpeedTest).s() != 0) {
			svc->detailFixed = true;
			if (v.global(kGlobalDetail).s() > 0) { LOGI("graphic detail was %d after the speed test; using full detail", v.global(kGlobalDetail).s()); v.global(kGlobalDetail) = I(0); }
		}
		// Top of the game loop, or inside one of the game's full-screen sub-screens (global 502 is set): Game.replay
		// re-enters those itself, so they restore cleanly. Anywhere else (dialogs, animations) the save waits.
		if (v.depth() != 1 && v.global(kGlobalScreen).isZero()) return;
		int week = v.global(kGlobalWeek).s();
		if (!svc->pending && week > 0 && svc->lastWeek > 0 && week != svc->lastWeek) svc->requestSave("Autosave: week " + std::to_string(week));
		if (week > 0) svc->lastWeek = week;
		if (!svc->pending) return;
		if (svc->pendingNeedsGame && v.global(kGlobalPlayer1).isZero()) return;   // still in the intro: no player object yet
		svc->pending = false;
		LOGI("writing save at top of game loop (week %d, game clock %d)", week, G->ticks);
		std::string path = writeSave(v, *svc, svc->pendingDesc + "  (week " + std::to_string(week) + ")", week);
		if (svc->afterSave) { auto cb = std::move(svc->afterSave); svc->afterSave = nullptr; cb(path); }
	};

	vm.setKernel("SaveGame", [svc](Vm &v, int, Value *) -> Value {
		LOGI("SaveGame kernel called (call depth %d); save will be written at the next top-level wait", v.depth());
		svc->requestSave("Saved game");
		return I(1);
	});
	vm.setKernel("CheckSaveGame", [svc](Vm &, int, Value *) -> Value { return I(svc->list().empty() ? 0 : 1); });
	vm.setKernel("GetSaveFiles", [svc](Vm &v, int argc, Value *a) -> Value {
		if (argc < 3) return I(0);
		// The game only needs to know whether any save exists; the real choice is made by the host's list.
		std::vector<SaveInfo> l = svc->list();
		int count = (int)l.size();
		Value *slots = v.cell(a[2]);
		if (count > 0) {
			for (size_t i = 0; i < 36; i++) v.setByte(a[1], (int)i, i < l[0].desc.size() && i < 35 ? (uint8_t)l[0].desc[i] : 0);
			if (slots) { slots[0] = I(1); slots[1] = I(0xffff); }
		} else if (slots) slots[0] = I(0xffff);
		return I(count);
	});
	vm.setKernel("RestoreGame", [svc](Vm &, int, Value *) -> Value {
		std::vector<SaveInfo> l = svc->list();
		if (l.empty() || !svc->chooser) return I(0);
		LOGI("RestoreGame kernel called: %zu saves", l.size());
		std::string path = svc->chooser(l);
		if (path.empty()) return I(0);
		throw RestoreRequested{path};
	});
	return svc;
}

bool resumeFromSave(Vm &vm, const std::string &file, std::string *err) {
	std::vector<uint8_t> d;
	Header h;
	if (!readFile(file, d) || !readHeader(d, h)) { if (err) *err = "cannot read " + file; return false; }
	std::vector<uint8_t> body(d.begin() + (long)h.bodyAt, d.end());
	if (!vm.loadState(body, err)) { LOGE("loadState failed: %s", err ? err->c_str() : ""); return false; }
	LOGI("state loaded (%zu bytes); replaying the screen", body.size());
	// Globals (see the game's Main script): 1 = the game object, 3 = game speed, 4 = quit flag, 19 = animation interval.
	Value game = vm.global(1);
	vm.send(game, "replay");
	while (vm.global(4).isZero()) {
		vm.send(game, "doit");
		vm.global(19) = vm.callKernelByName("Wait", {vm.global(3)});
	}
	return true;
}

std::string describeSave(const SaveInfo &s) { return stamp(s.time) + "  " + s.desc; }

} // namespace jones
