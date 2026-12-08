// In-game chat for online games: a background thread follows the game's event feed (chat lines and which turn they came after);
// the game thread reads the lines for the recap card, the chat log screen and the on-screen notice for new messages.
#pragma once
#include <atomic>
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "netclient.h"

namespace jones {

class ChatLog {
public:
	struct Line { int id = 0, afterSeq = 0, seat = -1; std::string name, text; uint64_t arrived = 0; bool fresh = false; };

	ChatLog(const NetClient &net, int gid, int mySeat) : _net(net), _gid(gid), _my(mySeat) {}   // the thread gets its own copy of the session
	~ChatLog() { stop(); }
	void start() { if (_run) return; _run = true; _th = std::thread([this] { loop(); }); }
	void stop() { _run = false; if (_th.joinable()) _th.join(); }
	int gid() const { return _gid; }

	std::vector<Line> all() const { std::lock_guard<std::mutex> l(_mu); return _lines; }

	// Display lines (name: text, wrapped) of everything said after turn `seq` was played and before the next one.
	std::vector<std::string> during(int seq, size_t width) const {
		std::vector<std::string> out;
		std::lock_guard<std::mutex> l(_mu);
		for (const Line &c : _lines) if (c.afterSeq == seq) wrap(out, c.name + ": " + c.text, width);
		return out;
	}
	std::vector<std::string> everything(size_t width) const {
		std::vector<std::string> out;
		std::lock_guard<std::mutex> l(_mu);
		for (const Line &c : _lines) wrap(out, c.name + ": " + c.text, width);
		return out;
	}
	// The newest message from someone else that arrived while we were playing, for a few seconds after it came.
	std::string toast() const {
		uint64_t now = nowMs();
		std::lock_guard<std::mutex> l(_mu);
		for (size_t i = _lines.size(); i-- > 0;) {
			const Line &c = _lines[i];
			if (c.fresh && c.seat != _my && now - c.arrived < 7000) return c.name + ": " + c.text;
			if (c.fresh && now - c.arrived >= 7000) break;
		}
		return std::string();
	}
	void markRead() { std::lock_guard<std::mutex> l(_mu); for (Line &c : _lines) c.fresh = false; }

	static uint64_t nowMs() { return (uint64_t)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

	static void wrap(std::vector<std::string> &out, const std::string &s, size_t w) {
		size_t pos = 0; bool first = true;
		while (pos < s.size()) {
			size_t n = std::min(w - (first ? 0 : 2), s.size() - pos);
			if (pos + n < s.size()) { size_t sp = s.rfind(' ', pos + n); if (sp != std::string::npos && sp > pos) n = sp - pos; }
			out.push_back((first ? "" : "  ") + s.substr(pos, n));
			pos += n;
			while (pos < s.size() && s[pos] == ' ') pos++;
			first = false;
		}
		if (s.empty()) out.push_back("");
	}

private:
	void loop() {
		int since = 0, seq = 0;
		bool history = true;   // the first answer is everything said before this session: not news
		while (_run) {
			NetReply r = _net.events(_gid, since, 4);
			if (!r.ok) { for (int i = 0; i < 20 && _run; i++) std::this_thread::sleep_for(std::chrono::milliseconds(100)); continue; }
			const Json &evs = r.json["events"];
			uint64_t now = nowMs();
			std::lock_guard<std::mutex> l(_mu);
			for (size_t i = 0; i < evs.size(); i++) {
				const Json &e = evs[i];
				since = std::max(since, (int)e["id"].num());
				if (e["kind"].str() == "chat") {
					Line c; c.id = (int)e["id"].num(); c.afterSeq = seq; c.seat = (int)e["data"]["seat"].num(-1);
					c.name = e["data"]["name"].str(); c.text = e["data"]["text"].str(); c.arrived = now; c.fresh = !history;
					_lines.push_back(c);
				} else {
					int s = (int)e["data"]["seq"].num(-1);
					if (s >= 0) seq = s;
				}
			}
			history = false;
		}
	}

	NetClient _net;
	int _gid, _my;
	mutable std::mutex _mu;
	std::vector<Line> _lines;
	std::atomic<bool> _run{false};
	std::thread _th;
};

} // namespace jones
