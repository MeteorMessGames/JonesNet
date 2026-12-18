// Recorder for test builds: F10 starts and stops, at any moment (intro, menus, host screens, online games).
// A recording is a folder recordings/rec-<date>-<time>/:
//   frames/NNNNNN.qoi  what the window showed, about 10 pictures a second (only when the picture changed), scaled
//                      down to at most 960 wide. QOI images: tools/rec2video.sh makes an .mp4 of them.
//   frames.txt         "N ms" for every picture: ms since F10. The last line "end ms" is when F10 stopped it.
//   events.txt         "ms poll type message modifiers x y" for every event handed to the game
//   jones.log          the log up to the stop
//   info.txt           version, what was running, how long, pictures kept and dropped, whether a snapshot was made
// Offline, once a game is under way (a player exists, top of the game loop), it also makes the exact-replay set:
//   start.sav   snapshot (the live game restarts from it at once, invisibly, so a replay begins in the same state)
//   inputs.txt  "poll type message modifiers x y" from that snapshot (the rig's `dump` format:
//               load start.sav + replay inputs.txt plays it back headless)
//   mouse.txt   "poll x y" whenever the pointer moved
//   end.sav     snapshot at the first safe point after F10 stopped it (what a faithful replay must reach)
#pragma once
#ifdef JONES_TEST_BUILD
#include "kernels.h"
#include "log.h"
#include "sdl_frontend.h"
#include "version.h"
#include <SDL.h>
#include <condition_variable>
#include <cstdio>
#include <ctime>
#include <deque>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <vector>

namespace jones {

class Recorder {
public:
	explicit Recorder(SdlFrontend &fe) : _fe(fe) {}
	~Recorder() { stopVideo("program closed"); }

	bool busy() const { return _video; }

	// F10. `saves` is the running offline game's save service: null when no game is running or online (`what` says
	// what is running, for info.txt).
	void toggle(const std::shared_ptr<SaveService> &saves, const std::string &assetKey, const std::string &what) {
		if (!_video) {
			startVideo(what);
			_key = assetKey;
			if (saves) {   // also the exact-replay snapshot, as soon as the game can save
				_snap = Starting;
				_wanted = true;
				saves->afterSave = [this](const std::string &path) { begin(path); };
				saves->requestSave("Recording start", true);
			}
			return;
		}
		if (_snap == Active) {   // the end snapshot follows at the first safe point; the pictures stop now
			_snap = Ending;
			_saves = saves;
			_stopWanted = true;
		} else if (_snap == Starting) {
			_wanted = false;   // the start snapshot never came: no exact-replay set (begin() throws away a late one)
			_snap = Idle;
		}
		stopVideo("F10");
	}

	// The game was rebuilt, restored or is quitting: close the exact-replay set (without an end snapshot). The
	// pictures go on: they do not depend on the game.
	void interrupt() {
		if (_restarting) { _restarting = false; return; }   // the restore that begins a snapshot is not an interruption
		if (_snap == Active || _snap == Ending) endSnapshot("", false);
		else if (_snap == Starting) { _snap = Idle; _wanted = false; }
	}

private:
	enum State { Idle, Starting, Active, Ending };
	struct Frame { uint32_t ms; int w, h; std::vector<uint32_t> px; };
	SdlFrontend &_fe;
	// pictures and events
	bool _video = false;
	std::string _dir, _what;
	uint64_t _t0 = 0;
	std::time_t _started = 0;
	std::vector<std::string> _events;
	std::mutex _mu;
	std::condition_variable _cv;
	std::deque<Frame> _queue;
	bool _quit = false;
	std::thread _writer;
	int _kept = 0, _dropped = 0, _same = 0;
	uint64_t _lastHash = 0;
	std::vector<std::string> _frameLines;
	// exact-replay set
	State _snap = Idle;
	bool _wanted = false, _snapDone = false;
	std::string _key, _snapNote = "none (not an offline game under way)";
	std::shared_ptr<SaveService> _saves;
	bool _stopWanted = false, _restarting = false;
	long _endRequest = -1, _base = 0, _endPoll = 0;
	std::vector<std::string> _inputs, _mouse;
	int _lx = -1, _ly = -1;

	uint32_t ms() const { return (uint32_t)(SDL_GetTicks64() - _t0); }

	void note(const std::string &m) {
		LOGI("%s", m.c_str());
		_fe.setTitle("Jones in the Fast Lane [TEST BUILD] - " + m);
	}

	void startVideo(const std::string &what) {
		mkdir_("recordings");
		char name[48];
		_started = std::time(nullptr);
		std::strftime(name, sizeof name, "rec-%Y%m%d-%H%M%S", std::localtime(&_started));
		_dir = std::string("recordings/") + name;
		mkdir_(_dir.c_str());
		mkdir_((_dir + "/frames").c_str());
		_what = what;
		_t0 = SDL_GetTicks64();
		_kept = _dropped = _same = 0; _lastHash = 0;
		_events.clear(); _frameLines.clear();
		_snapNote = "none (not an offline game under way)";
		_snapDone = false;
		_quit = false;
		_writer = std::thread([this]() { writerLoop(); });
		_video = true;
		_fe.setFrameTap([this](const uint32_t *px, int w, int h) { grab(px, w, h); }, 100);
		_fe.setRecordTap([this](long poll, const InputEvent *e, int mx, int my) { tap(poll, e, mx, my); });
		_fe.setRecIndicator(2);
		note("RECORDING to " + _dir + " (F10 stops)");
	}

	void stopVideo(const std::string &why) {
		if (!_video) return;
		_video = false;
		const uint32_t end = ms();
		_fe.setFrameTap(nullptr);
		if (_snap != Active && _snap != Ending) _fe.setRecordTap(nullptr);
		_fe.setRecIndicator(0);
		{ std::lock_guard<std::mutex> g(_mu); _quit = true; }
		_cv.notify_all();
		if (_writer.joinable()) _writer.join();
		_frameLines.push_back("end " + std::to_string(end));
		writeLines(_dir + "/frames.txt", _frameLines);
		writeLines(_dir + "/events.txt", _events);
		copyFile("jones.log", _dir + "/jones.log");
		writeInfo(end, why);
		note("recording saved: " + _dir + " (" + std::to_string(end / 1000) + " s, " + std::to_string(_kept) + " pictures)");
	}

	void writeInfo(uint32_t end, const std::string &why) {
		char when[32];
		std::strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", std::localtime(&_started));
		writeLines(_dir + "/info.txt", {
			std::string("build: ") + JONES_VERSION + " (" + std::to_string(JONES_BUILD) + ", " + JONES_PLATFORM + ") test build",
			std::string("started: ") + when,
			"running: " + _what,
			"length: " + std::to_string(end) + " ms (stopped by " + why + ")",
			"pictures: " + std::to_string(_kept) + " kept, " + std::to_string(_same) + " unchanged skipped, " + std::to_string(_dropped) + " dropped (writer behind)",
			"game events: " + std::to_string(_events.size()),
			"exact-replay set: " + _snapNote,
			"video: tools/rec2video.sh <this folder>",
		});
	}

	// On the game thread: scale down at once (cheap), hand over to the writer.
	void grab(const uint32_t *px, int w, int h) {
		const int step = (w + 959) / 960;
		Frame f;
		f.ms = ms();
		f.w = w / step; f.h = h / step;
		f.px.resize((size_t)f.w * f.h);
		for (int y = 0; y < f.h; y++) {
			const uint32_t *row = px + (size_t)y * step * w;
			uint32_t *out = &f.px[(size_t)y * f.w];
			for (int x = 0; x < f.w; x++) out[x] = row[x * step];
		}
		uint64_t hsh = 1469598103934665603ull ^ ((uint64_t)f.w << 32 | (uint32_t)f.h);
		for (uint32_t v : f.px) hsh = (hsh ^ v) * 1099511628211ull;
		if (hsh == _lastHash) { _same++; return; }
		_lastHash = hsh;
		std::lock_guard<std::mutex> g(_mu);
		if (_queue.size() >= 12) { _dropped++; return; }
		_frameLines.push_back(std::to_string(_kept) + " " + std::to_string(f.ms));
		_kept++;
		_queue.push_back(std::move(f));
		_cv.notify_one();
	}

	void writerLoop() {
		int n = 0;
		for (;;) {
			Frame f;
			{
				std::unique_lock<std::mutex> g(_mu);
				_cv.wait(g, [this]() { return _quit || !_queue.empty(); });
				if (_queue.empty()) return;   // quit, and everything written
				f = std::move(_queue.front());
				_queue.pop_front();
			}
			char name[32];
			snprintf(name, sizeof name, "/frames/%06d.qoi", n++);
			writeQoi(_dir + name, f);
		}
	}

	// QOI (qoiformat.org): lossless, fast, and small for flat pixel art.
	static void writeQoi(const std::string &path, const Frame &f) {
		std::vector<uint8_t> o;
		o.reserve(f.px.size() + 64);
		auto be32 = [&](uint32_t v) { o.push_back(v >> 24); o.push_back(v >> 16); o.push_back(v >> 8); o.push_back(v); };
		o.insert(o.end(), {'q', 'o', 'i', 'f'});
		be32((uint32_t)f.w); be32((uint32_t)f.h);
		o.push_back(3); o.push_back(0);   // RGB, sRGB
		uint8_t idx[64][3] = {};
		int pr = 0, pg = 0, pb = 0, run = 0;
		const size_t n = f.px.size();
		for (size_t i = 0; i < n; i++) {
			const int r = (f.px[i] >> 16) & 255, g = (f.px[i] >> 8) & 255, b = f.px[i] & 255;
			if (r == pr && g == pg && b == pb) {
				if (++run == 62 || i == n - 1) { o.push_back(0xc0 | (run - 1)); run = 0; }
				continue;
			}
			if (run) { o.push_back(0xc0 | (run - 1)); run = 0; }
			const int h = (r * 3 + g * 5 + b * 7 + 255 * 11) % 64;
			if (idx[h][0] == r && idx[h][1] == g && idx[h][2] == b) o.push_back(h);
			else {
				idx[h][0] = r; idx[h][1] = g; idx[h][2] = b;
				const int dr = (int8_t)(r - pr), dg = (int8_t)(g - pg), db = (int8_t)(b - pb);
				const int drg = dr - dg, dbg = db - dg;
				if (dr >= -2 && dr <= 1 && dg >= -2 && dg <= 1 && db >= -2 && db <= 1) o.push_back(0x40 | (dr + 2) << 4 | (dg + 2) << 2 | (db + 2));
				else if (dg >= -32 && dg <= 31 && drg >= -8 && drg <= 7 && dbg >= -8 && dbg <= 7) { o.push_back(0x80 | (dg + 32)); o.push_back((drg + 8) << 4 | (dbg + 8)); }
				else { o.push_back(0xfe); o.push_back(r); o.push_back(g); o.push_back(b); }
			}
			pr = r; pg = g; pb = b;
		}
		o.insert(o.end(), {0, 0, 0, 0, 0, 0, 0, 1});
		if (FILE *fp = fopen(path.c_str(), "wb")) { fwrite(o.data(), 1, o.size(), fp); fclose(fp); }
	}

	// --- exact-replay set (offline games) ---
	void begin(const std::string &savePath) {
		if (!_wanted || !_video) { if (!savePath.empty()) std::remove(savePath.c_str()); return; }   // F10 stopped first
		if (savePath.empty() || std::rename(savePath.c_str(), (_dir + "/start.sav").c_str()) != 0) {
			_snapNote = "failed (could not write start.sav)";
			_snap = Idle;
			return;
		}
		_inputs.clear(); _mouse.clear();
		_base = _fe.polls();
		_lx = _ly = -1;
		_endRequest = -1; _endPoll = 0;
		_snap = Active;
		_snapNote = "start.sav at " + std::to_string(ms()) + " ms, still going";
		LOGI("recording: exact-replay snapshot %s/start.sav", _dir.c_str());
		// Go on from the very snapshot a replay will load, so the two begin in exactly the same state.
		_restarting = true;
		throw RestoreRequested{_dir + "/start.sav"};
	}

	void tap(long pollAbs, const InputEvent *e, int mx, int my) {
		if (_video && e) {
			char b[112];
			snprintf(b, sizeof b, "%u %ld %d %d %d %d %d", ms(), pollAbs, e->type, e->message, e->modifiers, e->x, e->y);
			_events.push_back(b);
		}
		if (_snap != Active && _snap != Ending) return;
		const long poll = pollAbs - _base;
		if (_stopWanted && _saves) {
			_stopWanted = false;
			_endRequest = poll;
			_saves->afterSave = [this](const std::string &path) { endSnapshot(path, true); };
			_saves->requestSave("Recording end", true);
		}
		if (e) {
			char b[96];
			snprintf(b, sizeof b, "%ld %d %d %d %d %d", poll, e->type, e->message, e->modifiers, e->x, e->y);
			_inputs.push_back(b);
		}
		if (mx != _lx || my != _ly) {
			char b[48];
			snprintf(b, sizeof b, "%ld %d %d", poll, mx, my);
			_mouse.push_back(b);
			_lx = mx; _ly = my;
		}
		_endPoll = poll;
	}

	void endSnapshot(const std::string &savePath, bool clean) {
		if (!_video) _fe.setRecordTap(nullptr);
		bool haveEnd = false;
		if (!savePath.empty()) haveEnd = std::rename(savePath.c_str(), (_dir + "/end.sav").c_str()) == 0;
		writeLines(_dir + "/inputs.txt", _inputs);
		writeLines(_dir + "/mouse.txt", _mouse);
		_snapNote = std::string(clean && haveEnd ? "complete" : "interrupted (no end.sav)") + ": start.sav, inputs.txt (" +
		            std::to_string(_inputs.size()) + " inputs, " + std::to_string(_endPoll) + " polls), end request poll " +
		            std::to_string(_endRequest) + ", asset key " + _key +
		            "; replay: rig  load start.sav, replay inputs.txt (also requests the end snapshot at the recorded poll)";
		_snap = Idle;
		LOGI("recording: exact-replay set %s", _snapNote.c_str());
		if (!_video) {   // the pictures stopped first: info.txt was written then; add the snapshot's outcome
			std::vector<std::string> lines;
			if (FILE *f = fopen((_dir + "/info.txt").c_str(), "rb")) {
				char buf[1024];
				while (fgets(buf, sizeof buf, f)) { std::string l(buf); while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back(); lines.push_back(l.rfind("exact-replay set:", 0) == 0 ? "exact-replay set: " + _snapNote : l); }
				fclose(f);
			}
			writeLines(_dir + "/info.txt", lines);
		}
	}

	static void writeLines(const std::string &path, const std::vector<std::string> &lines) {
		if (FILE *f = fopen(path.c_str(), "wb")) {
			for (auto &l : lines) { fputs(l.c_str(), f); fputc('\n', f); }
			fclose(f);
		}
	}
	static void copyFile(const std::string &from, const std::string &to) {
		FILE *a = fopen(from.c_str(), "rb");
		if (!a) return;
		if (FILE *b = fopen(to.c_str(), "wb")) {
			char buf[65536];
			size_t n;
			while ((n = fread(buf, 1, sizeof buf, a)) > 0) fwrite(buf, 1, n, b);
			fclose(b);
		}
		fclose(a);
	}
	static void mkdir_(const char *p) {
#ifdef _WIN32
		mkdir(p);
#else
		mkdir(p, 0777);
#endif
	}
};

} // namespace jones
#endif
