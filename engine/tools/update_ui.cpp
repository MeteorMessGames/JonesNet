#include "update_ui.h"
#include "log.h"
#include "version.h"
#include <SDL.h>
#include <atomic>
#include <cstdlib>
#include <thread>

namespace jones {

static std::string upper(std::string s) { for (auto &c : s) c = (char)toupper((unsigned char)c); return s; }

static std::string mb(long long bytes) {
	char b[32];
	snprintf(b, sizeof b, "%.1f MB", bytes / 1048576.0);
	return b;
}

void UpdateUi::whatsNew(const std::vector<ReleaseNotes> &notes) {
	std::vector<SdlFrontend::Edition> eds;
	for (auto &n : notes) {
		SdlFrontend::Edition e{upper(n.version), upper(n.date), {}};
		for (auto &it : n.items) e.items.push_back(upper(it));
		eds.push_back(e);
	}
	if (eds.empty()) eds.push_back({JONES_VERSION, "", {"NO NOTES FOR THIS VERSION."}});
	fe.newspaper(eds);
}

void UpdateUi::offer(const UpdateInfo &u, bool required) {
	LOGI("update offer: %s (required for online: %d)", u.version.c_str(), (int)required);
	for (;;) {
		int choice = -1;
		const ReleaseNotes *n = u.notesFor(u.version);
		long long total = 0;
		for (auto &f : u.files) total += f.size;
		fe.menu(required ? "YOUR COPY IS OUT OF DATE" : "A NEW VERSION OF JONES IS HERE", [&](std::vector<MenuRow> &r) {
			fe.compactMenu(true);
			r.clear();
			if (required) {
				r.push_back({"Online games need version " + u.version + ". You have " JONES_VERSION ".", "", false});
				r.push_back({"Games you are in carry on after the update, by the rules they started with.", "", false});
			} else {
				r.push_back({"Version " + u.version + " is ready. You have " JONES_VERSION ".", "", false});
				if (n) for (size_t i = 0; i < n->items.size() && i < 3; i++) r.push_back({"* " + n->items[i], "", false});
			}
			if (total > 0) r.push_back({"About " + mb(total) + ". Saved games and settings are kept.", "", false});
			r.push_back({"Update now", "", true});
			r.push_back({"What's in it", "", true});
			r.push_back({required ? "Play offline" : "Later", "", true});
		}, [&](int row, int) { choice = row; return true; });
		// the three buttons are the last rows: count the text rows built above
		int rowsBefore = (required ? 2 : 1 + (n ? (int)std::min<size_t>(3, n->items.size()) : 0)) + (total > 0 ? 1 : 0);
		int b = choice - rowsBefore;
		if (b == 0) { run(u); return; }
		if (b == 1) { whatsNew(u.notes); continue; }
		LOGI("update: %s", required ? "playing offline" : "later");
		return;
	}
}

void UpdateUi::run(const UpdateInfo &u) {
	for (;;) {
		std::atomic<bool> cancel{false}, finished{false};
		std::atomic<long long> done{0}, total{0};
		bool ok = false;
		std::string err;
		NetClient copy = net;
		std::thread worker([&, copy]() mutable {
			ok = downloadUpdate(copy, u, [&](long long d, long long t) { done = d; total = t; }, cancel, err);
			finished = true;
		});
		bool kept = fe.computerScreen([&](SdlFrontend::ComputerState &st) {
			long long t = total, d = done;
			int pct = t > 0 ? (int)(d * 100 / t) : 0;
			st.glass = "DOWNLOADING";
			st.pct = pct;
			st.line = "DOWNLOADING VERSION " + u.version + "   " + std::to_string(pct) + "%";
			st.sub = t > 0 ? mb(d) + " OF " + mb(t) : "";
			return finished.load();
		}, true);
		if (!kept) cancel = true;
		worker.join();
		if (!kept) { LOGI("update: download cancelled"); return; }
		if (ok) {
			std::string ierr;
			uint64_t t0 = SDL_GetTicks64();
			bool installed = false, tried = false;
			fe.computerScreen([&](SdlFrontend::ComputerState &st) {   // INSTALLING (at least a moment, so it can be read), then RESTARTING
				uint64_t ms = SDL_GetTicks64() - t0;
				st.glass = ms < 1500 || !installed ? "INSTALLING" : "RESTARTING";
				st.line = st.glass == "INSTALLING" ? "INSTALLING VERSION " + u.version : "VERSION " + u.version + " IS INSTALLED";
				st.sub = st.glass == "INSTALLING" ? "DOWNLOAD CHECKED" : "JONES WILL OPEN AGAIN BY ITSELF";
				if (ms > 700 && !tried) { tried = true; installed = installUpdate(u, ierr); if (!installed) return true; }
				return ms > 2800;
			}, false);
			if (installed) {
				if (beforeRestart) beforeRestart();
				LOGI("update: restarting into %s", u.version.c_str());
				if (relaunch(argc, argv)) { SDL_Quit(); std::_Exit(0); }
				err = "the new version is installed but could not be started: open Jones again";
			} else err = ierr;
		}
		LOGW("update failed: %s", err.c_str());
		int choice = -1;
		fe.menu("COULD NOT UPDATE JONES", [&](std::vector<MenuRow> &r) {
			fe.compactMenu(true);
			r.clear();
			r.push_back({upper(err.substr(0, 1)) + err.substr(1) + ".", "", false});
			if (err.find("installed") == std::string::npos) r.push_back({"Nothing was changed: you still have version " JONES_VERSION ".", "", false});
			r.push_back({"Try again", "", true});
			r.push_back({"Play offline", "", true});
		}, [&](int row, int) { choice = row; return true; });
		if (choice != (err.find("installed") == std::string::npos ? 2 : 1)) return;
	}
}

} // namespace jones
