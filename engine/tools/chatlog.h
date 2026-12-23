// In-game chat for online games: a background thread follows the game's event feed (chat lines and which turn they came after);
// the game thread reads the lines for the recap card, the chat log screen and the on-screen notice for new messages.
#pragma once
#include <atomic>
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <mutex>
#include <condition_variable>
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
	void start() {
		if (_run) return;
		_run = true;
		_sender = std::thread([this, net = _net]() mutable { sendLoop(net); });   // its own copy of the session, made before the poller runs
		_th = std::thread([this] { loop(); });
	}
	void stop() {
		{ std::lock_guard<std::mutex> l(_qmu); _run = false; }
		_qcv.notify_all();
		if (_th.joinable()) _th.join();
		if (_sender.joinable()) _sender.join();
	}

	// Send a line without holding up the game (a live game keeps running while it goes): one sender thread takes
	// them in order. It comes back through the event feed like everyone else's; a refusal is kept for sendError().
	void send(const std::string &text) {
		{ std::lock_guard<std::mutex> l(_qmu); _queue.push_back(text); }
		_qcv.notify_all();
	}
	// The last refusal, for a few seconds after it came.
	std::string sendError() const {
		std::lock_guard<std::mutex> l(_mu);
		return !_sendError.empty() && nowMs() - _errorAt < 7000 ? _sendError : std::string();
	}
	size_t count() const { std::lock_guard<std::mutex> l(_mu); return _lines.size(); }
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
	// The newest message (anyone's, our own too) that arrived while we were playing, for a few seconds after it came.
	std::string toast() const {
		uint64_t now = nowMs();
		std::lock_guard<std::mutex> l(_mu);
		for (size_t i = _lines.size(); i-- > 0;) {
			const Line &c = _lines[i];
			if (c.fresh && now - c.arrived < 7000) return c.name + ": " + c.text;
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
	void sendLoop(NetClient &net) {
		for (;;) {
			std::string text;
			{
				std::unique_lock<std::mutex> l(_qmu);
				_qcv.wait(l, [this] { return !_run || !_queue.empty(); });
				if (!_run) return;
				text = _queue.front(); _queue.erase(_queue.begin());
			}
			NetReply r = net.chat(_gid, text);
			if (!r.ok) { std::lock_guard<std::mutex> l(_mu); _sendError = "Not sent: " + r.message; _errorAt = nowMs(); }
		}
	}
	void loop() {
		int since = 0, seq = 0;
		bool history = true;   // the first answer is everything said before this session: not news
		while (_run) {
			// Chat and finished turns only: woken by every chunk of live moves, this poll alone sent ~3 requests a second,
			// and two games behind one home connection ran into the server's per-address limit (their moves were refused).
			NetReply r = _net.events(_gid, since, 4, "chat,turn,skip,done");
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
	std::thread _sender;
	std::mutex _qmu;
	std::condition_variable _qcv;
	std::vector<std::string> _queue;
	std::string _sendError;
	uint64_t _errorAt = 0;
};

} // namespace jones
