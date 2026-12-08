// Gameplay recorder for test builds (F10 starts and stops). A recording is a folder under recordings/:
//   start.sav   snapshot taken at the first safe point after F10
//   inputs.txt  "poll type message modifiers x y" for every event handed to the game (same format as the rig's
//               `dump`, so  load start.sav  +  replay inputs.txt  plays it back headless)
//   mouse.txt   "poll x y" whenever the pointer moved
//   end.sav     snapshot taken at the first safe point after the second F10 (what a faithful replay must reach)
//   info.txt    what, when, how long, and whether it ended cleanly
// Poll numbers count from the start snapshot.
#pragma once
#ifdef JONES_TEST_BUILD
#include "kernels.h"
#include "log.h"
#include "sdl_frontend.h"
#include <cstdio>
#include <ctime>
#include <string>
#include <sys/stat.h>
#include <vector>

namespace jones {

class Recorder {
public:
	explicit Recorder(SdlFrontend &fe) : _fe(fe) {}

	bool busy() const { return _state != Idle; }

	// F10. `saves` is the running game's save service (null when no game is running).
	void toggle(const std::shared_ptr<SaveService> &saves, const std::string &assetKey) {
		if (!saves) { note("recording: no game is running yet"); return; }
		if (_state == Idle) {
			_state = Starting;
			_key = assetKey;
			note("recording: will start as soon as a game is under way ...");
			saves->afterSave = [this](const std::string &path) { begin(path); };
			saves->requestSave("Recording start", true);
		} else if (_state == Active) {
			_state = Ending;
			_saves = saves;
			_stopWanted = true;   // the tap places the request at an exact poll, so a replay can place it at the same one
			note("recording: stopping ...");
		} else note(_state == Starting ? "recording: still starting" : "recording: still stopping");
	}

	// The game was rebuilt, restored or is quitting: close whatever is open (without an end snapshot).
	void interrupt() {
		if (_restarting) { _restarting = false; return; }   // the restore that begins a recording is not an interruption
		if (_state == Active || _state == Ending) end("", false);
		else if (_state == Starting) { _state = Idle; _fe.setRecIndicator(false); }
	}

private:
	enum State { Idle, Starting, Active, Ending };
	SdlFrontend &_fe;
	State _state = Idle;
	std::string _dir, _key;
	std::shared_ptr<SaveService> _saves;
	bool _stopWanted = false, _restarting = false;
	long _endRequest = -1;
	long _base = 0, _endPoll = 0;
	long long _t0 = 0;
	std::vector<std::string> _inputs, _mouse;
	int _lx = -1, _ly = -1;

	void note(const std::string &m) {
		LOGI("%s", m.c_str());
		_fe.setTitle("Jones in the Fast Lane [TEST BUILD] - " + m);
	}

	void begin(const std::string &savePath) {
		mkdir_("recordings");
		char name[48];
		std::time_t t = std::time(nullptr);
		std::strftime(name, sizeof name, "rec-%Y%m%d-%H%M%S", std::localtime(&t));
		_dir = std::string("recordings/") + name;
		mkdir_(_dir.c_str());
		if (savePath.empty() || std::rename(savePath.c_str(), (_dir + "/start.sav").c_str()) != 0) {
			note("recording: could not write the start snapshot");
			_state = Idle;
			return;
		}
		_inputs.clear(); _mouse.clear();
		_base = _fe.polls();
		_t0 = (long long)t;
		_lx = _ly = -1;
		_fe.setInputTap([this](long poll, const InputEvent *e, int mx, int my) { tap(poll - _base, e, mx, my); });
		_fe.setRecIndicator(true);
		_state = Active;
		note("RECORDING to " + _dir + " (F10 stops)");
		// Start the live game from the very snapshot a replay will load, so the two begin in exactly the same state.
		_restarting = true;
		throw RestoreRequested{_dir + "/start.sav"};
	}

	void tap(long poll, const InputEvent *e, int mx, int my) {
		if (_state != Active && _state != Ending) return;
		if (_stopWanted && _saves) {
			_stopWanted = false;
			_endRequest = poll;
			_saves->afterSave = [this](const std::string &path) { end(path, true); };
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

	void end(const std::string &savePath, bool clean) {
		_fe.setInputTap(nullptr);
		_fe.setRecIndicator(false);
		bool haveEnd = false;
		if (!savePath.empty()) haveEnd = std::rename(savePath.c_str(), (_dir + "/end.sav").c_str()) == 0;
		writeLines(_dir + "/inputs.txt", _inputs);
		writeLines(_dir + "/mouse.txt", _mouse);
		std::vector<std::string> info = {
			"build: test build",
			"asset key: " + _key,
			"started: " + std::to_string(_t0),
			"polls: " + std::to_string(_endPoll),
			"end request poll: " + std::to_string(_endRequest),
			"inputs: " + std::to_string(_inputs.size()),
			std::string("ended: ") + (clean && haveEnd ? "cleanly (end.sav written)" : "interrupted (no end.sav)"),
			"replay: rig  load start.sav, replay inputs.txt (also requests the end snapshot at the recorded poll)",
		};
		writeLines(_dir + "/info.txt", info);
		note("recording saved: " + _dir + " (" + std::to_string(_inputs.size()) + " inputs, " + std::to_string(_endPoll) + " polls)" + (clean && haveEnd ? "" : " - interrupted"));
		_state = Idle;
	}

	static void writeLines(const std::string &path, const std::vector<std::string> &lines) {
		if (FILE *f = fopen(path.c_str(), "wb")) {
			for (auto &l : lines) { fputs(l.c_str(), f); fputc('\n', f); }
			fclose(f);
		}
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
