// Take-a-turn online play. A game is one deterministic timeline: it starts from a fresh VM seeded from the game id, and
// each turn is the list of inputs the active player fed it. The server keeps the logs in order; every client rebuilds
// the position by replaying them, then plays its own turn live and uploads the log when the turn ends.
//
// Setup first: segment k (k < players) is seat k choosing their goals; it ends at the poll where the goal screen closes.
// The title, player-count and character screens are decided by the lobby and clicked through unseen. After that, the turn
// changes exactly when global 302 (the active player object) changes. A segment (turn) ends at the poll where the hook
// first sees the change; events belong to the segment in which they were handed to the game. Segment k is played by
// seat k % players.
#pragma once
#include "netclient.h"
#include "sdl_frontend.h"
#include "vm.h"
#include "log.h"
#include <SDL.h>
#include <atomic>
#include <cstdlib>
#include <chrono>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <thread>
#include <string>
#include <vector>

namespace jones {

struct OnlineLeave {};   // thrown out of the VM to go back to the title/menu (the game stays on the server)
struct OnlineRejoin {};  // thrown out of the VM to load the same online game again from the server's turns

// The active player's state for the test control channel's "status" (server/standin.py drives a client by it).
// Online every status has it; offline only with JONES_STATUS_PLAYER (a debugging switch).
inline std::string playerStatus(Vm *vm) {
	std::string st;
	if (vm) {   // what a bot driving this client needs (server/standin.py): text box, the player's job, cash and place
		int works = -1, cash = -1, enrolled = -1;
		Value p = vm->global(302);
		if (!p.isZero()) try { works = vm->send(p, "worksAt").s(); cash = vm->send(p, "cash").s(); enrolled = vm->send(p, "enrollments").s(); } catch (const VmError &) {}
		st += " box=" + std::string(vm->global(506).isZero() ? "0" : "1") + " works=" + std::to_string(works) + " cash=" + std::to_string(cash) + " place=" + std::to_string(vm->global(457).s()) +
		      " hours=" + std::to_string(vm->global(323).s()) + " enrolled=" + std::to_string(enrolled);   // hours of the week used (60 ends it)
		// More for the bot (read-only lookups, as the game's own Goods objectAtIndex: and the Player's properties):
		// bank balance, rent (per month, owed, weeks paid ahead), wage and occupation (a job item's indexNum), dependability, experience, clothes (casual 36,
		// dress 35, business 34: quantity left), the job's clothes (uniform) and the degrees finished.
		if (!p.isZero()) try {
			auto prop = [&](const char *n) { return std::to_string(vm->send(p, n).s()); };
			auto quan = [&](Value list, int index) -> int {
				int n = vm->send(list, "size").s();
				for (int i = 0; i < n; i++) { Value it = vm->send(list, "at", {I(i)}); if (!it.isZero() && vm->send(it, "indexNum").s() == index) return vm->send(it, "quantity").s(); }
				return 0;
			};
			Value cons = vm->send(p, "consumables"), edu = vm->send(p, "education");
			const int home = vm->send(p, "livesAt").s() == 0 ? 40 : 41;
			st += " bank=" + prop("bankBal") + " rent=" + prop("curRent") + " rentowed=" + prop("rentOwed") + " livesat=" + prop("livesAt") +
			      " rentweeks=" + std::to_string(cons.isZero() ? 0 : quan(cons, home)) + " wage=" + prop("wage") + " occ=" + prop("occupation") + " dep=" + prop("dependibility") +
			      " exp=" + prop("experience") + " uniform=" + prop("uniform") +
			      " econ=" + std::to_string(vm->global(309).s());   // the economy index: shop prices follow it
			if (!cons.isZero()) st += " clothes=" + std::to_string(quan(cons, 36)) + "," + std::to_string(quan(cons, 35)) + "," + std::to_string(quan(cons, 34));
			std::string deg;
			if (!edu.isZero()) for (int i = 0, n = vm->send(edu, "size").s(); i < n; i++) {
				Value it = vm->send(edu, "at", {I(i)});
				if (!it.isZero() && vm->send(it, "quantity").s() >= vm->send(it, "unitsToGraduate").s()) deg += (deg.empty() ? "" : ",") + std::to_string(vm->send(it, "indexNum").s());
			}
			st += " degrees=" + (deg.empty() ? std::string("-") : deg);
			// The four goals (money, happiness, education, career) and how far along, as the goal screen has them, and
			// the durables owned (indexNum) - the first of each kind bought makes the player happier.
			{
				static const char *g[4] = {"monGoal", "hapGoal", "eduGoal", "carGoal"}, *sv[4] = {"monStat", "hapStat", "eduStat", "carStat"};
				std::string gs, ss;
				for (int i = 0; i < 4; i++) { gs += (i ? "," : "") + prop(g[i]); ss += (i ? "," : "") + prop(sv[i]); }
				st += " goals=" + gs + " stats=" + ss;
				std::string own;
				Value dur = vm->send(p, "durables");
				if (!dur.isZero()) for (int i = 0, n = vm->send(dur, "size").s(); i < n; i++) {
					Value it = vm->send(dur, "at", {I(i)});
					if (!it.isZero() && vm->send(it, "quantity").s() > 0) own += (own.empty() ? "" : ",") + std::to_string(vm->send(it, "indexNum").s());
				}
				st += " owns=" + (own.empty() ? std::string("-") : own);
			}
			// Hi-Tech U's own rule (university.sc): a class can be taken while enrollments > degrees + courses in
			// progress, or == with this course in progress. The bot enrolls by it.
			std::string prog;
			if (!edu.isZero()) for (int i = 0, n = vm->send(edu, "size").s(); i < n; i++) {
				Value it = vm->send(edu, "at", {I(i)});
				if (it.isZero()) continue;
				const int q = vm->send(it, "quantity").s();
				if (q > 0 && q < vm->send(it, "unitsToGraduate").s()) prog += (prog.empty() ? "" : ",") + std::to_string(vm->send(it, "indexNum").s());
			}
			st += " numdeg=" + prop("numDegrees") + " inprog=" + (prog.empty() ? std::string("-") : prog);
		} catch (const VmError &) {}
		if (getenv("JONES_STATUS_PLAYER") && !p.isZero()) {   // debugging: every property of the active player, by name
			Obj *o = vm->objectAt(p);
			Obj *c = o ? vm->classByNumber(o->props[0].off) : nullptr;
			if (o && c) for (size_t i = 4; i < o->props.size() && i < c->def->propSelectors.size(); i++) {
				uint16_t id = c->def->propSelectors[i];
				st += " p." + (id < vm->selectorNames().size() ? vm->selectorNames()[id] : std::to_string(id)) + "=" + std::to_string(o->props[i].s());
			}
			for (int i = 0; i < 700; i++) { Value v = vm->global(i); if (v.seg == 0) st += " g" + std::to_string(i) + "=" + std::to_string(v.s()); }
			try {   // the open dialog's script (the computer player's moves in a building): where it is and what it waits for
				Value d = vm->global(502);
				Value sc = d.isZero() ? Value() : vm->send(d, "script");
				if (!sc.isZero()) for (const char *n : {"state", "cycles", "seconds", "register", "ticks"}) try { st += std::string(" s.") + n + "=" + std::to_string(vm->send(sc, n).s()); } catch (const VmError &) {}
				Value ls = vm->global(558);   // the speech sync in progress
				st += " sync=" + std::string(ls.isZero() ? "0" : "1");
			} catch (const VmError &) {}
		}
	}
	return st;
}

class TurnPlay {
public:
	struct Hooks {
		std::function<void(bool)> mute;                        // true while fast-forwarding a replay
		std::function<void(const std::string &)> notice;       // modal message
		std::function<std::vector<std::string>(int seq)> chatDuring;   // chat lines said after turn `seq` was played, for the recap card
		std::function<bool()> speaking;                        // a voice line is playing: a replay never fast-forwards through it
		std::function<void()> redraw;                          // repaint the whole picture on the next poll (a still screen would stay as the fast-forward left it)
		std::function<void()> present;                         // show the current picture now (with its notices), while the game is held
		bool watchAll = false;                                 // "watch from the start": every move is shown, not just the ones since my last turn
		bool live = false;                                     // live game: moves are streamed to the other players as they happen
		std::vector<int> avatars;                              // the character (0-3) each seat plays; used to skip the setup screens
	};

	TurnPlay(SdlFrontend &fe, NetClient &net, int gid, int mySeat, std::vector<std::string> names, Hooks h)
		: _fe(fe), _net(net), _gid(gid), _my(mySeat), _names(std::move(names)), _h(std::move(h)) {}

	// Call once the fresh VM exists, before it runs.
	void attach(Vm &vm) {
		_vm = &vm;
		if (!fetch()) fail("Could not load the game from the server.");
		_fe.resetPolls();   // the timeline counts polls from the start of this game, whatever the host did before
		_fe.setPollHook([this](long poll) { hook(poll); });
		_fe.setInputTap([this](long poll, const InputEvent *e, int mx, int my) { tap(poll, e, mx, my); });
		LOGI("online %d: attached, %zu turns on the server, I am seat %d of %zu", _gid, _hist.size(), _my, _names.size());
	}
	~TurnPlay() { stopOut(); stopIn(); }
	void detach() {
		if (_mode == Live) { flushOut(_fe.polls(), true); stopOut(true); }   // quitting mid-turn: the moves so far stay on the server for next time
		stopOut(); stopIn();
		_fe.setPollHook(nullptr);
		_fe.setInputTap(nullptr);
		_fe.setInputSource(nullptr);
		_fe.setTurbo(false);
		if (_h.mute) _h.mute(false);
	}

	bool live() const { return _mode == Live; }
	// The player whose live moves the game is held for (after a second without them), or empty.
	const std::string &waitingFor() const { return _waitingFor; }
	// The line along the bottom of the picture about the turn being followed, or empty: who it is held for, the
	// countdown to a stand-in bot when they lost their connection, and that a bot (run by the server) plays for them.
	std::string noticeLine() const {
		if (_mode != Replay || !_liveWatch || _names.empty()) return std::string();
		const std::string who = _names[seatOf(_seg)];
		if (_sBot) return who + " IS AWAY: A BOT IS PLAYING";
		if (_waitingFor.empty()) return std::string();
		int left = _sLeft;
		if (left < 0) return "WAITING FOR " + _waitingFor + " ...";
		left -= (int)((SDL_GetTicks64() - _sAt) / 1000);
		return who + " LOST CONNECTION - BOT IN " + std::to_string(std::max(0, left));
	}

	// F1 in an online game: every player's goals and how far along they are, one player per page.
	void showStats() {
		if (!_vm || _mode == Pre || _mode == None) return;
		size_t shown = (size_t)_my < _names.size() ? (size_t)_my : 0;
		for (bool again = true; again;) {
			again = false;
			_fe.menu("GOALS AND STATS", [&](std::vector<MenuRow> &r) {
				r.clear();
				statRows(r, shown);
				r.push_back({"Next player", "", true});
				r.push_back({"Close", "", true});
			}, [&](int row, int) {
				if (row == kStatRows) { shown = (shown + 1) % _names.size(); again = true; }
				return true;
			});
		}
	}
	int seat() const { return _my; }
	// For the test control channel's "status": where the online timeline is.
	std::string ctlStatus() {
		static const char *names[] = {"none", "setup", "replay", "live", "waiting", "resume"};
		std::string st = "online=" + std::to_string(_gid) + " mode=" + names[_mode] + " turn=" + std::to_string(_seg + 1) + " turns=" + std::to_string(_hist.size()) +
		       " seat=" + std::to_string(_my) + " turnseat=" + std::to_string(_names.empty() ? 0 : (int)seatOf(_seg));
		if (_vm) st += playerStatus(_vm);
		return st;
	}
	// Tab while watching a move: play the rest of it at full speed.
	void skip() { if (_mode == Replay && _watch && !_liveWatch) { _skip = true; _fast = true; _fe.setTurbo(true); if (_h.mute) _h.mute(true); } }

private:
	struct Ev { long poll; int type, msg, mods, x, y; };
	struct Mv { long poll; int x, y; };
	// seat: whose turn it was (from the server; -1 for one being played); forfeit: the turn that took a player whose
	// clock ran out out of the game (the game's own Delete Current Player, Ctrl-Z, is let through only in it).
	struct Seg { std::vector<Ev> ev; std::vector<Mv> mv; long end = 0; std::string hash; int seat = -1; bool forfeit = false; };
	enum Mode { None, Pre, Replay, Live, Wait, Resume };

	// ---------- live relay ----------
	// The active player's client posts their input in small chunks as it happens (a background thread); the others run
	// the same turn from the stream, a little behind, and stop at the newest poll they have been given. The finished turn
	// still goes up as the record, replaces the stream, and is checked exactly like a replayed turn.
	std::atomic<bool> _outRun{false};
	std::thread _outTh;
	std::mutex _outMu;
	struct OutJob { int base, n; long upto; std::string log; };
	std::deque<OutJob> _jobs;
	int _outN = 0;
	long _outLast = 0;
	size_t _sentEv = 0, _sentMv = 0;

	void startOut() {
		stopOut();
		_outRun = true; _outN = 0; _outLast = segStart(_seg); _sentEv = _sentMv = 0;
		{ std::lock_guard<std::mutex> l(_outMu); _jobs.clear(); }
		_outTh = std::thread([this, net = _net, gid = _gid, base = (int)_seg]() mutable {
			while (_outRun) {
				OutJob j;
				{
					std::lock_guard<std::mutex> l(_outMu);
					if (_jobs.empty()) j.n = -1; else { j = _jobs.front(); _jobs.pop_front(); }
				}
				if (j.n < 0) { std::this_thread::sleep_for(std::chrono::milliseconds(30)); continue; }
				// Until it is through: a chunk dropped here left the others stuck until the whole turn was saved (they
				// cannot skip a missing chunk). The server stores a repeated chunk once, so sending it again is safe.
				for (int tries = 0; _outRun; tries++) {
					NetReply r = net.live(gid, j.base, j.n, j.upto, j.log);
					if (r.ok) break;
					if (r.status == 409 || r.status == 413) { _outRun = false; break; }   // not our turn any more / too big: the stream is over
					if (tries == 2) LOGW("online %d: live moves %d not sent yet (%s); trying again", gid, j.n, r.message.c_str());
					std::this_thread::sleep_for(std::chrono::milliseconds(tries < 5 ? 300 : 1000));
				}
			}
		});
	}
	void stopOut(bool drain = false) {
		for (int i = 0; drain && i < 200 && _outRun; i++) {   // up to ~6 s for the last chunks to go out
			{ std::lock_guard<std::mutex> l(_outMu); if (_jobs.empty()) break; }
			std::this_thread::sleep_for(std::chrono::milliseconds(30));
		}
		_outRun = false;
		if (_outTh.joinable()) _outTh.join();
	}

	// Called from the poll hook on our own live turn: everything up to the previous poll is complete.
	void flushOut(long poll, bool force = false) {
		if (!_outRun || (!force && poll - _outLast < 18)) return;
		Seg c;
		c.ev.assign(_liveSeg.ev.begin() + _sentEv, _liveSeg.ev.end());
		c.mv.assign(_liveSeg.mv.begin() + _sentMv, _liveSeg.mv.end());
		_sentEv = _liveSeg.ev.size(); _sentMv = _liveSeg.mv.size();
		OutJob j{(int)_seg, _outN++, poll - 1, b64(encode(c, _outLast))};
		_outLast = poll - 1;
		std::lock_guard<std::mutex> l(_outMu);
		_jobs.push_back(std::move(j));
	}

	std::atomic<bool> _inRun{false};
	std::thread _inTh;
	std::mutex _inMu;
	std::vector<Ev> _inEv;
	std::vector<Mv> _inMv;
	long _inHorizon = -1, _inLast = 0;
	int _inN = 0;
	bool _inFinished = false, _inRestart = false, _inCaught = false;
	bool _liveWatch = false;    // the segment is being followed from the stream (a placeholder sits in _hist[_seg])
	// The seat being followed, from the game view that comes with each event reply: a server-run stand-in bot plays it
	// (_sBot), or seconds left before one does (_sLeft, -1: not counting down) as of _sAt.
	std::atomic<bool> _sBot{false};
	std::atomic<int> _sLeft{-1};
	bool _removal = false;   // my seat's clock ran out: this client (the server's stand-in bot) plays the turn that takes it out
	// Whose turn segment k is: the server's record for turns played; after them, the next seat still in the game
	// (a seat whose removal turn has been played is out, as the game's own turn order has it).
	size_t seatOf(size_t k) const {
		const size_t n = _names.size();
		if (!n) return 0;
		if (k < _hist.size() && _hist[k].seat >= 0) return (size_t)_hist[k].seat;
		if (k < n || k == 0) return k % n;
		size_t s = seatOf(k - 1);
		std::vector<bool> out(n, false);
		for (size_t i = 0; i < k && i < _hist.size(); i++) if (_hist[i].forfeit) out[seatOf(i)] = true;
		for (size_t i = 0; i < n; i++) { s = (s + 1) % n; if (!out[s]) break; }
		return s;
	}
public:
	// The turn being run takes a player out (see Seg::forfeit): the same on every client, played or replayed.
	bool removalTurn() const { return _seg < _hist.size() ? _hist[_seg].forfeit : (_mode == Live || _mode == Resume) && _removal; }
private:
	std::atomic<uint64_t> _sAt{0};
	bool _realtime = false;     // never fast-forward this segment

	void startIn() {
		stopIn();
		{ std::lock_guard<std::mutex> l(_inMu); _inEv.clear(); _inMv.clear(); _inHorizon = -1; _inN = 0; _inFinished = _inRestart = _inCaught = false; _inLast = segStart(_seg); }
		_sBot = false; _sLeft = -1;
		_inRun = true;
		_inTh = std::thread([this, net = _net, gid = _gid, turn = (int)_seg]() mutable {
			int since = 0;
			while (_inRun) {
				NetReply r = net.events(gid, since, 3);
				if (!r.ok) { for (int i = 0; i < 10 && _inRun; i++) std::this_thread::sleep_for(std::chrono::milliseconds(100)); continue; }
				const Json &evs = r.json["events"];
				std::lock_guard<std::mutex> l(_inMu);
				for (size_t i = 0; i < evs.size(); i++) {
					const Json &e = evs[i];
					since = std::max(since, (int)e["id"].num());
					std::string k = e["kind"].str();
					const Json &d = e["data"];
					if (k == "live") {
						if ((int)d["turn"].num(-1) != turn) continue;
						int n = (int)d["n"].num(-1);
						if (n == 0 && _inN > 0) { _inRestart = true; continue; }
						if (n != _inN) continue;   // a chunk went missing: stall until the turn itself arrives
						Seg c;
						if (!decode(unb64(d["log"].str()), _inLast, c)) continue;
						for (auto &x : c.ev) _inEv.push_back(x);
						for (auto &x : c.mv) _inMv.push_back(x);
						_inLast = _inHorizon = (long)d["upto"].num();
						_inN++;
					} else if ((k == "turn" || k == "done" || k == "skip") && (int)d["seq"].num(-1) > turn) _inFinished = true;
				}
				standinInfo(r.json["game"], seatOf((size_t)turn));
				_inCaught = true;
			}
		});
	}
	void stopIn() { _inRun = false; if (_inTh.joinable()) _inTh.join(); }

	void standinInfo(const Json &g, size_t seat) {
		const Json &s = g["seats"][seat];
		if (s.isNull()) return;
		const bool bot = s["standin"].boolean();
		const int away = s["away_for"].num(0), wait = g["standin_wait"].num(60);
		_sLeft = !bot && away >= 10 ? std::max(0, wait - away) : -1;   // every connected client polls every few seconds
		_sAt = SDL_GetTicks64();
		if (bot != _sBot) LOGI("online %d: %s", _gid, (_names[seat] + (bot ? " is away: a stand-in bot plays for them" : " is back")).c_str());
		_sBot = bot;
	}

	// Moves what the stream delivered into the placeholder; blocks (keeping the window alive) until the stream covers `poll`.
	void livePull(long poll) {
		uint64_t t0 = SDL_GetTicks64();
		bool stalled = false;
		long horizon = -1;
		for (;;) {
			bool fin, restart, caught;
			{
				std::lock_guard<std::mutex> l(_inMu);
				Seg &ph = _hist[_seg];
				for (auto &x : _inEv) ph.ev.push_back(x);
				for (auto &x : _inMv) ph.mv.push_back(x);
				_inEv.clear(); _inMv.clear();
				fin = _inFinished; restart = _inRestart; caught = _inCaught; horizon = _inHorizon;
			}
			if (restart) { stopIn(); rejoin(_names[seatOf(_seg)] + " started the turn again"); }
			if (fin) { finishLive(); return; }
			if (caught && poll <= horizon) break;
			stalled = true;
			holdNotice(t0);
			InputEvent e;
			_fe.pollRaw(e);
			_fe.servicePeek();   // a look at the game's goal meter or statistics while the moves are on their way
			SDL_Delay(4);
		}
		endHold();
		// Joined late (or the stream got ahead): fast-forward, muted, until about a second behind the player, then follow in real time.
		const long behind = horizon - poll;
		if (!_fast && behind > 300) { setFast(true); LOGI("online %d: catching up with the live turn (%ld polls behind)", _gid, behind); }
		else if (_fast && behind < 60) setFast(false);
		if (!_fast && stalled && SDL_GetTicks64() - t0 > 100) { _fe.setTurbo(true); _fe.setTurbo(false); }   // restart pacing from here instead of catching up in a burst
		// A little behind (the player's game paused to load speech, then ran on; the moves came late): play about 20%
		// faster until back within a second, so the delay doesn't stay for the rest of the turn. Above 300 polls the
		// fast-forward above takes over.
		if (!_fast && !stalled) {
			if (!_hurrying && behind > 100) { _hurrying = true; LOGI("online %d: %ld polls behind the player; speeding up a little", _gid, behind); }
			else if (_hurrying && behind < 50) _hurrying = false;
			if (_hurrying) _fe.hurry(3);
		}
	}
	bool _hurrying = false;

	// Held for more than a second: say so on the picture (a still picture with stopped music looks like a hang).
	std::string _waitingFor;
	void endHold() {
		if (_waitingFor.empty()) return;
		_waitingFor.clear();
		if (_h.mute) _h.mute(_fast);
	}
	std::string _shownNotice;
	void holdNotice(uint64_t t0) {
		if (!_waitingFor.empty()) {   // held: the countdown and the stand-in news change the line on a picture that stands still
			std::string n = noticeLine();
			if (n != _shownNotice) { _shownNotice = n; if (_h.present) _h.present(); }
			return;
		}
		if (SDL_GetTicks64() - t0 < 1000) return;
		_waitingFor = _names[seatOf(_seg)];
		LOGI("online %d: waiting for %s's moves", _gid, _waitingFor.c_str());
		if (_h.mute) _h.mute(true);   // the game's clock stands still: the music would hang on its last notes
		if (_h.present) _h.present();
	}

	// The turn is on the server: swap the stream for the recorded turn (same prefix, complete).
	// A turn finished by someone else (a stand-in bot taking over from an away player starts it afresh) does not
	// begin with the moves already played here: the game is loaded again, up to date, instead.
	void finishLive() {
		stopIn();
		Seg played = std::move(_hist.back());
		_hist.pop_back();
		_liveWatch = false;
		if (!fetch() || _hist.size() <= _seg) fail("Could not load the turn that was just played.");
		const Seg &rec = _hist[_seg];
		bool same = played.ev.size() <= rec.ev.size() && played.mv.size() <= rec.mv.size();
		for (size_t i = 0; same && i < played.ev.size(); i++) {
			const Ev &a = played.ev[i], &b = rec.ev[i];
			same = a.poll == b.poll && a.type == b.type && a.msg == b.msg && a.mods == b.mods && a.x == b.x && a.y == b.y;
		}
		for (size_t i = 0; same && i < played.mv.size(); i++) same = played.mv[i].poll == rec.mv[i].poll && played.mv[i].x == rec.mv[i].x && played.mv[i].y == rec.mv[i].y;
		if (!same) rejoin(_names[seatOf(_seg)] + "'s turn was played again from its start" + (_sBot ? " by a stand-in bot" : ""));
	}
	void waitFinished() {
		uint64_t t0 = SDL_GetTicks64();
		for (;;) {
			bool fin;
			{ std::lock_guard<std::mutex> l(_inMu); fin = _inFinished; }
			if (fin) break;
			holdNotice(t0);
			InputEvent e;
			_fe.pollRaw(e);
			_fe.servicePeek();
			SDL_Delay(5);
		}
		endHold();
		finishLive();
	}

	// ---------- resuming a half-played turn ----------
	// The input chunks of the turn in progress stay on the server until the turn is posted. Coming back to your own turn,
	// they are replayed as your input (fast, silent) up to the last recorded poll, and then you carry on live.
	Seg _resume;
	long _resumeUpto = 0;
	int _resumeN = 0;

	bool loadPartial() {
		std::map<int, std::pair<std::string, long>> chunks;
		int since = 0;
		for (;;) {
			NetReply r = _net.events(_gid, since, 0);
			if (!r.ok) return false;
			const Json &evs = r.json["events"];
			for (size_t i = 0; i < evs.size(); i++) {
				since = std::max(since, (int)evs[i]["id"].num());
				const Json &d = evs[i]["data"];
				if (evs[i]["kind"].str() == "live" && (int)d["turn"].num(-1) == (int)_seg) chunks[(int)d["n"].num(-1)] = {d["log"].str(), (long)d["upto"].num()};
			}
			if (evs.size() < 200) break;
		}
		_resume = Seg();
		long last = segStart(_seg);
		int n = 0;
		for (; chunks.count(n); n++) {
			Seg c;
			if (!decode(unb64(chunks[n].first), last, c)) break;
			for (auto &x : c.ev) _resume.ev.push_back(x);
			for (auto &x : c.mv) _resume.mv.push_back(x);
			last = chunks[n].second;
		}
		_resumeN = n; _resumeUpto = last;
		return n > 0;
	}

	void goLive() {
		_mode = Live;
		_fe.setInputSource(nullptr);
		_fe.setTurbo(false);
		if (_h.mute) _h.mute(false);
		_fe.flushInput();
		_fe.warpMouse(_px, _py);
		if (_h.redraw) _h.redraw();
		_liveSeg = std::move(_resume);
		startOut();
		_outN = _resumeN; _outLast = _resumeUpto; _sentEv = _liveSeg.ev.size(); _sentMv = _liveSeg.mv.size();
		LOGI("online %d: resumed your turn (segment %zu) at poll %ld, %zu events kept, dialog \"%s\"", _gid, _seg + 1, _resumeUpto, _liveSeg.ev.size(), dialogName().c_str());
	}

	// ---------- the winner's celebration ----------
	// The game plays Jones celebrating with the winner's character at the start of the winning turn, before it records the
	// win. That stretch is always shown at normal speed with sound, even when the rest of the replay is skipped.
	bool winning() {
		if (_seg < _names.size()) return false;
		Value a = _vm->global(302);
		if (a.isZero()) return false;
		try {
			if (_vm->send(a, "finStat").s() != 0) return false;
			static const char *g[4] = {"monGoal", "hapGoal", "eduGoal", "carGoal"}, *st[4] = {"monStat", "hapStat", "eduStat", "carStat"};
			for (int i = 0; i < 4; i++) {
				int goal = _vm->send(a, g[i]).s();
				if (_vm->send(a, st[i]).s() < goal) return false;
			}
			return true;
		} catch (const VmError &) { return false; }
	}
	bool _winAnswered = false;
	int _turnWeek = 0;
	int _winWait = 0;
	long _winAt = -1000;
	bool _winNow = false;
	bool ceremony(long poll) {
		if (poll - _winAt >= 20) { _winAt = poll; _winNow = winning(); }
		return _winNow;
	}
	void setFast(bool f) { if (f != _fast) { _fast = f; _fe.setTurbo(f); if (_h.mute) _h.mute(f); } }

	SdlFrontend &_fe;
	NetClient &_net;
	int _gid, _my;
	std::vector<std::string> _names;
	Hooks _h;
	Vm *_vm = nullptr;
	std::vector<Seg> _hist;       // turns that are on the server (and already played here once replayed)
	size_t _seg = 0;              // the segment being played
	Mode _mode = None;
	Value _cur;                   // active player object
	size_t _ei = 0, _mi = 0;
	int _px = 160, _py = 100;     // pointer as last logged
	Seg _liveSeg;
	bool _watch = false, _fast = false, _skip = false, _skipRest = false;
	size_t _watchIdx = 0, _watchTotal = 0;
	long _boxSince = -1, _held = 0;   // _held: polls kept at normal speed for dialogue that would otherwise have been skipped
	bool _sawDialog = false, _inGoals = false;
	long _autoNext = 0, _preStart = 0;
	int _apx = 160, _apy = 100;   // pointer while the unseen steps run
	std::vector<InputEvent> _auto;

	// Release check (tools/replay-check.sh): replay every turn on the server unseen, then stop with an exit status:
	// 0 when this client reaches its own turn with every turn matching, 1 when a turn fails to replay.
	static bool verifyRun() { return getenv("JONES_VERIFY_REPLAY") != nullptr; }
	[[noreturn]] void verifyExit(int code, const std::string &m) {
		LOGI("online %d: replay check: %s", _gid, m.c_str());
		printf("replay check: %s\n", m.c_str());
		fflush(stdout);
		std::_Exit(code);
	}

	// The game is loaded again from the server (the same as rejoining it from the menu), with a notice why.
	[[noreturn]] void rejoin(const std::string &why) {
		if (verifyRun()) fail(why);
		LOGI("online %d: %s; loading the game again to catch up", _gid, why.c_str());
		throw OnlineRejoin();   // no notice box: it would wait for a click, and the catch-up shows on screen anyway
	}

	[[noreturn]] void fail(const std::string &m) {
		LOGW("online %d: %s", _gid, m.c_str());
		if (verifyRun()) verifyExit(1, "FAILED at turn " + std::to_string(_seg + 1) + ": " + m);
		if (_h.notice) _h.notice(m);
		throw OnlineLeave();
	}

	// ---------- encoding ----------
	static void putVar(std::string &o, unsigned long v) { while (v >= 128) { o += (char)(v | 128); v >>= 7; } o += (char)v; }
	static bool getVar(const std::string &s, size_t &p, unsigned long &v) {
		v = 0;
		for (int sh = 0; p < s.size() && sh < 35; sh += 7) { unsigned char c = (unsigned char)s[p++]; v |= (unsigned long)(c & 127) << sh; if (!(c & 128)) return true; }
		return false;
	}
	static unsigned long zig(long v) { return v < 0 ? ((unsigned long)(-v) << 1) - 1 : (unsigned long)v << 1; }
	static long unzig(unsigned long v) { return (v & 1) ? -(long)((v + 1) >> 1) : (long)(v >> 1); }
	static std::string b64(const std::string &in) {
		static const char *t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
		std::string o;
		for (size_t i = 0; i < in.size(); i += 3) {
			unsigned v = (unsigned char)in[i] << 16 | (i + 1 < in.size() ? (unsigned char)in[i + 1] << 8 : 0) | (i + 2 < in.size() ? (unsigned char)in[i + 2] : 0);
			o += t[v >> 18 & 63]; o += t[v >> 12 & 63];
			o += i + 1 < in.size() ? t[v >> 6 & 63] : '='; o += i + 2 < in.size() ? t[v & 63] : '=';
		}
		return o;
	}
	static std::string unb64(const std::string &in) {
		std::string o;
		unsigned v = 0; int bits = 0;
		for (char c : in) {
			int d = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
			if (d < 0) continue;
			v = v << 6 | d; bits += 6;
			if (bits >= 8) { bits -= 8; o += (char)(v >> bits & 255); }
		}
		return o;
	}
	static std::string encode(const Seg &s, long start) {
		std::string o;
		putVar(o, s.ev.size());
		long prev = start;
		for (auto &e : s.ev) { putVar(o, (unsigned long)(e.poll - prev)); prev = e.poll; if (e.type < 255) o += (char)e.type; else { o += (char)255; putVar(o, (unsigned long)e.type); }   // 255: the joystick's 0x100/0x200 follow in full (rules 4)
			putVar(o, e.msg); o += (char)e.mods; putVar(o, e.x); putVar(o, e.y); }
		putVar(o, s.mv.size());
		prev = start;
		int lx = 0, ly = 0;
		for (auto &m : s.mv) { putVar(o, (unsigned long)(m.poll - prev)); prev = m.poll; putVar(o, zig(m.x - lx)); putVar(o, zig(m.y - ly)); lx = m.x; ly = m.y; }
		return o;
	}
	static bool decode(const std::string &b, long start, Seg &s) {
		size_t p = 0;
		unsigned long n, v;
		if (!getVar(b, p, n)) return false;
		long prev = start;
		for (unsigned long i = 0; i < n; i++) {
			Ev e;
			if (!getVar(b, p, v)) return false;
			prev += (long)v; e.poll = prev;
			if (p >= b.size()) return false;
			e.type = (unsigned char)b[p++];
			if (e.type == 255) { if (!getVar(b, p, v)) return false; e.type = (int)v; }
			if (!getVar(b, p, v)) return false; e.msg = (int)v;
			if (p >= b.size()) return false;
			e.mods = (unsigned char)b[p++];
			if (!getVar(b, p, v)) return false; e.x = (int)v;
			if (!getVar(b, p, v)) return false; e.y = (int)v;
			s.ev.push_back(e);
		}
		if (!getVar(b, p, n)) return false;
		prev = start;
		int lx = 0, ly = 0;
		for (unsigned long i = 0; i < n; i++) {
			Mv m;
			if (!getVar(b, p, v)) return false; prev += (long)v; m.poll = prev;
			if (!getVar(b, p, v)) return false; lx += (int)unzig(v);
			if (!getVar(b, p, v)) return false; ly += (int)unzig(v);
			m.x = lx; m.y = ly;
			s.mv.push_back(m);
		}
		return true;
	}

	// ---------- server ----------
	long segStart(size_t k) const { return k == 0 ? 0 : _hist[k - 1].end; }

	// Pulls every turn after the ones already held. False when the server cannot be reached.
	bool fetch() {
		for (;;) {
			NetReply r = _net.turns(_gid, (int)_hist.size());
			if (!r.ok) { _lastError = r.message; return false; }
			const Json &t = r.json["turns"];
			for (size_t i = 0; i < t.size(); i++) {
				if (t[i]["seq"].num() != (int)_hist.size() + 1) continue;
				const Json &st = t[i]["state"];
				Seg s;
				s.end = (long)st["end"].num();
				s.hash = st["hash"].str();
				s.seat = (int)t[i]["seat"].num(-1);
				s.forfeit = st["forfeit"].boolean();
				if (t[i]["kind"].str() == "skip" || !decode(unb64(st["log"].str()), segStart(_hist.size()), s)) { _lastError = "a turn on the server could not be read"; return false; }
				_hist.push_back(std::move(s));
			}
			if (t.size() < 200) return true;
		}
	}
	std::string _lastError;

	// Seat of the first player who has met all four goals (the game sets finStat when it shows the winner), or -1.
	int winnerSeat() {
		try {
			Value list = _vm->exportOf(1, 2);
			for (size_t i = 0; i < _names.size(); i++) {
				Value p = _vm->send(list, "at", {I((int)i)});
				if (!p.isZero() && _vm->send(p, "finStat").s() != 0) return (int)i;
			}
		} catch (const VmError &) {}
		return -1;
	}

	void upload(long poll, const std::string &hash, bool final) {
		std::string st = "{\"v\":2,\"end\":" + std::to_string(poll) + ",\"hash\":" + Json::quote(hash) + (_removal ? ",\"forfeit\":true" : "") + ",\"log\":" + Json::quote(b64(encode(_liveSeg, segStart(_seg)))) + "}";
		std::string sum = "{\"events\":" + std::to_string(_liveSeg.ev.size()) + "}";
		for (;;) {
			// The upload runs on its own thread while the "sending turn" screen is shown.
			NetReply r;
			std::atomic<bool> finished{false};
			std::thread sender([&, net = _net]() mutable { r = net.postTurn(_gid, (int)_seg, st, sum, final); finished = true; });
			// live: no SENDING TURN screen, the game just goes on (the screen only if the server takes over 1.5 s)
			try { _fe.sendingScreen([&]() { return finished.load(); }, _h.live ? 0 : 3000, _h.live ? 1500 : 0); } catch (...) { sender.join(); throw; }
			sender.join();
			if (r.ok) { LOGI("online %d: turn %zu uploaded (%zu events, %zu bytes)%s", _gid, _seg + 1, _liveSeg.ev.size(), st.size(), final ? " - final" : ""); return; }
			if (r.status == 409 || r.status == 413) fail("The server did not accept your turn: " + r.message);
			bool retry = false;
			std::string why = r.message;
			_fe.menu("COULD NOT SEND YOUR TURN", [&](std::vector<MenuRow> &rows) {
				rows.clear();
				rows.push_back({why, "", false});
				rows.push_back({"Try again", "", true});
				rows.push_back({"Leave (the turn is lost)", "", true});
			}, [&](int row, int) { retry = row == 1; return true; });
			if (!retry) throw OnlineLeave();
		}
	}

	std::string digest() {
		unsigned long long h = 1469598103934665603ull;
		for (int i = 0; i < 700; i++) {
			Value v = _vm->global(i);
			if (v.seg != 0) continue;   // object and string pointers depend on memory layout; plain numbers are the game's state
			h = (h ^ (unsigned)i) * 1099511628211ull;
			h = (h ^ v.off) * 1099511628211ull;
		}
		char b[24];
		snprintf(b, sizeof b, "%016llx", h);
		return b;
	}

	// ---------- the timeline ----------
	void beginSegment() {
		if (_seg < _names.size() && _h.avatars.size() == _names.size()) { startPre(); return; }
		enterMode();
	}

	static constexpr int kStatRows = 10;   // rows statRows() adds; buttons follow
	struct PInfo { int goal[4] = {0, 0, 0, 0}, stat[4] = {0, 0, 0, 0}, cash = 0, pct = 0, wage = 0, degrees = 0; std::string title, employer; bool ok = false; };

	// String number `index` of text resource `res` (the game keeps job titles and employers in resource 700).
	std::string gameText(int res, int index) {
		const ResEntry *e = _vm->resources().find((uint8_t)ResType::Text, (uint16_t)res);
		std::vector<uint8_t> d;
		if (!e || index < 0 || !_vm->resources().read(*e, d)) return std::string();
		size_t p = 0;
		for (int i = 0; i < index; i++) { while (p < d.size() && d[p]) p++; p++; }
		std::string t;
		while (p < d.size() && d[p]) t += (char)d[p++];
		return t;
	}

	// Reads one player's goals and progress from the game (the same numbers the game's own goal screen uses).
	PInfo readPlayer(size_t seat) {
		PInfo pi;
		try {
			Value list = _vm->exportOf(1, 2);   // the game's list of players
			Value p = _vm->send(list, "at", {I((int)seat)});
			if (p.isZero()) return pi;
			static const char *g[4] = {"monGoal", "hapGoal", "eduGoal", "carGoal"}, *st[4] = {"monStat", "hapStat", "eduStat", "carStat"};
			int sg = 0, ss = 0;
			for (int i = 0; i < 4; i++) {
				pi.goal[i] = _vm->send(p, g[i]).s();
				pi.stat[i] = _vm->send(p, st[i]).s();
				sg += pi.goal[i];
				ss += std::min(pi.stat[i], pi.goal[i]);
			}
			pi.cash = _vm->send(p, "cash").s();
			pi.wage = _vm->send(p, "wage").s();
			pi.degrees = _vm->send(p, "numDegrees").s();
			int works = _vm->send(p, "worksAt").s();
			if (works) { pi.employer = gameText(700, works + 71); pi.title = gameText(700, _vm->send(p, "occupation").s()); }
			pi.pct = sg > 0 ? std::min(100, ss * 100 / sg) : 0;
			pi.ok = true;
		} catch (const VmError &) {}
		return pi;
	}

	// The player card, week and cash, the four goals with their percentages, and the overall percentage (10 rows).
	void statRows(std::vector<MenuRow> &r, size_t seat) {
		PInfo pi = readPlayer(seat);
		int week = _vm->global(372).s();
		int av = seat < _h.avatars.size() ? (_h.avatars[seat] & 3) : (int)(seat & 3);
		r.push_back({_names[seat], pi.ok ? "Week " + std::to_string(week) + "   $" + std::to_string(pi.cash) : "", false, av});
		static const char *nm[4] = {"Wealth", "Happiness", "Education", "Career"};
		for (int i = 0; i < 4; i++) {
			int pc = pi.goal[i] > 0 ? std::min(100, pi.stat[i] * 100 / pi.goal[i]) : 0;
			r.push_back({std::string(nm[i]) + (pi.ok ? "  " + std::to_string(pc) + "%  (" + std::to_string(std::min(pi.stat[i], pi.goal[i])) + " of " + std::to_string(pi.goal[i]) + ")" : ""), "", false});
		}
		r.push_back({std::string("All goals  ") + (pi.ok ? std::to_string(pi.pct) + "%" : ""), "", false});
		std::string job = pi.title.empty() ? "Not working" : pi.title + " at " + pi.employer;
		r.push_back({pi.ok ? "Job  " + job : "", "", false});
		r.push_back({pi.ok ? "Wage  " + (pi.title.empty() ? std::string("none") : "$" + std::to_string(pi.wage) + " an hour") : "", "", false});
		r.push_back({pi.ok ? "Degrees  " + std::to_string(pi.degrees) : "", "", false});   // (experience and dependability stay hidden, as in the game)
		r.push_back({"", "", false});
	}

	// Shown before an opponent's move plays. Returns true to watch it, false to skip ahead.
	bool recap(size_t seat) {
		bool watch = false;
		// What was said while this move was pending (after the previous turn, before this one): the last few lines.
		std::vector<std::string> said = _h.chatDuring ? _h.chatDuring((int)_seg) : std::vector<std::string>();
		if (said.size() > 4) said.erase(said.begin(), said.end() - 4);
		const int btn = said.empty() ? kStatRows : kStatRows - 1 + (int)said.size() + 1;   // the blank spacer row makes way for the chat header
		_fe.menu(_names[seat] + "'S TURN" + (_watchTotal > 1 ? "  (" + std::to_string(_watchIdx) + " OF " + std::to_string(_watchTotal) + ")" : std::string()), [&](std::vector<MenuRow> &r) {
			r.clear();
			statRows(r, seat);
			if (!said.empty()) {
				r.pop_back();
				r.push_back({"Chat", "", false});
				for (auto &l : said) r.push_back({"  " + l, "", false});
			}
			r.push_back({"Watch " + _names[seat] + "'s move", "", true});
			r.push_back({_h.watchAll ? "Skip this move" : "Skip to my turn", "", true});
		}, [&](int row, int) { watch = row == btn; return row == btn || row == btn + 1; });
		return watch;
	}

	void enterMode() {
		size_t seat = seatOf(_seg);
		_ei = _mi = 0;
		if (_seg < _hist.size()) {
			_mode = Replay;
			_realtime = false; _skip = false;
			// Watch the turns played since my own last one (everything if I have not played yet); older history is just fast-forwarded.
			size_t lastMine = 0; bool had = false;
			for (size_t k = 0; k < _hist.size(); k++) if (seatOf(k) == (size_t)_my) { lastMine = k; had = true; }
			_watch = _h.watchAll || !had || _seg > lastMine;
			if (_skipRest && !_h.watchAll) _watch = false;   // "Skip to my turn" was chosen for the moves since my last turn
			_watchTotal = 0; _watchIdx = 0;   // this move's place among the ones being shown: "1 of 2"
			if (_watch) for (size_t k = std::max(_names.size(), (_h.watchAll || !had) ? _names.size() : lastMine + 1); k < _hist.size(); k++) { _watchTotal++; if (k <= _seg) _watchIdx++; }
			if (verifyRun() || getenv("JONES_STANDIN")) _watch = false;   // the replay check and a stand-in bot's client watch nothing
			if (_seg < _names.size()) _watch = false;   // goal setting: never replay the choosing, the chosen levels are shown on your own goal screen
			if (_watch && _seg >= _names.size() && recap(seat) == false) { _watch = false; if (!_h.watchAll) _skipRest = true; }   // the recap is always shown before a move
			_fast = !_watch;
			_fe.setTurbo(_fast);
			if (_h.mute) _h.mute(_fast);
			_fe.setInputSource([this](long poll, InputEvent &e, int &mx, int &my) { return source(poll, e, mx, my); });
			return;
		}
		_winAnswered = false; _winWait = 0;
		if (verifyRun()) {
			if ((int)seat == _my) verifyExit(0, "ok, " + std::to_string(_hist.size()) + " turns replayed exactly");
			verifyExit(1, "FAILED: every turn replayed, but turn " + std::to_string(_seg + 1) + " is not this seat's");
		}
		if ((int)seat == _my && fetch() && _seg < _hist.size()) { enterMode(); return; }   // played meanwhile (while I caught up): replay it
		if ((int)seat == _my) _skipRest = false;
		if ((int)seat == _my) {   // take-a-turn: my clock, and whether this is the turn that takes me out (stand-in bot)
			_removal = false;
			if (!_h.live) { NetReply g = _net.game(_gid); if (g.ok) _removal = g.json["seats"][seat]["forfeit"].boolean(); }
		}   // my own turn: the next round's moves are shown again (not while waiting for an opponent's move: "Skip to my turn" still holds for it)
		if ((int)seat == _my && loadPartial()) {
			_mode = Resume;
			_watch = false; _realtime = false; _liveWatch = false;
			// _px/_py stay where the turns replayed before left the pointer, as for the player who began this turn and for
			// every replay of it (moving it made the resumed game differ from the recorded one before its first move)
			_fast = true;
			_fe.setTurbo(true);
			if (_h.mute) _h.mute(true);
			_fe.setInputSource([this](long poll, InputEvent &e, int &mx, int &my) { return source(poll, e, mx, my); });
			LOGI("online %d: resuming your unfinished turn (segment %zu): %zu events up to poll %ld", _gid, _seg + 1, _resume.ev.size(), _resumeUpto);
			return;
		}
		if ((int)seat == _my) {
			_mode = Live;
			_fe.setInputSource(nullptr);
			_fe.setTurbo(false);
			if (_h.mute) _h.mute(false);
			_fe.flushInput();
			_fe.warpMouse(_px, _py);
			_liveSeg = Seg();
			startOut();
			LOGI("online %d: your turn (segment %zu)", _gid, _seg + 1);
			return;
		}
		if (_h.live) {   // follow the turn as it is played
			_mode = Replay; _watch = true; _realtime = true; _liveWatch = true; _fast = false;
			Seg ph; ph.end = 1000000000L;   // "no end yet": fits a 32-bit long (Windows) with room for the +1200 checks below
			_hist.push_back(ph);
			_fe.setTurbo(false);
			if (_h.mute) _h.mute(false);
			_fe.setInputSource([this](long poll, InputEvent &e, int &mx, int &my) { return source(poll, e, mx, my); });
			startIn();
			LOGI("online %d: following %s live (segment %zu)", _gid, _names[seat].c_str(), _seg + 1);
			return;
		}
		_mode = Wait;
		_fe.setInputSource(nullptr);
		_fe.setTurbo(false);
		if (_h.mute) _h.mute(false);
		waitForTurns();
		enterMode();   // the turn is on the server now: replay it (the unseen run-up already ran)
	}

	void waitForTurns() {
		std::string who = _names[seatOf(_seg)];
		uint64_t last = 0, lastGame = 0;
		bool meOut = false;   // my own clock ran out: I only watch the others now
		auto waiting = [&]() {   // with the time left on their clock, in a take-a-turn game
			return (meOut ? "Your time ran out: you are out of this game. " : "") + std::string("Waiting for ") + who + " ...";   // (the clocks: on the game list, not here)
		};
		Json over;   // the game, once a clock running out has ended it
		auto clockFetch = [&]() {
			NetReply g = _net.game(_gid);
			if (g.ok) {
				if (g.json["status"].str() == "done" && !g.json["ended_by_forfeit"].isNull()) over = g.json;
				meOut = g.json["seats"][(size_t)std::max(0, _my)]["forfeit"].boolean();
			}
			lastGame = SDL_GetTicks64();
		};
		if (!_h.live) clockFetch();
		std::string line = waiting();
		bool leave = false;
		// The game's clock stands still here, so the music would hang on its last notes: silent until play resumes.
		if (_h.mute) _h.mute(true);
		_fe.menu("TAKE-A-TURN", [&](std::vector<MenuRow> &rows) {
			_fe.compactMenu(true);
			rows.clear();
			rows.push_back({line, "", false});
			rows.push_back({"You can close the game and come back later: it waits for your turn.", "", false});
			rows.push_back({"Leave game", "", true});
		}, [&](int row, int) { leave = row == 2; return true; },
		[&]() -> int {
			uint64_t now = SDL_GetTicks64();
			if (now - last < 3000) return 0;
			last = now;
			if (!fetch()) { line = "No connection: still trying ..."; return 1; }
			if (_hist.size() > _seg) return 2;
			if (!_h.live && now - lastGame >= 10000) clockFetch();
			if (!over.isNull()) return 2;
			line = waiting();
			return 1;
		});
		if (_h.mute) _h.mute(false);
		if (!over.isNull() && _hist.size() <= _seg) forfeitOver(over);
		if (_hist.size() <= _seg) { (void)leave; throw OnlineLeave(); }
	}

	// A take-a-turn game a clock ended (server: service._forfeit): who ran out, who won, everyone's goals as they stand.
	[[noreturn]] void forfeitOver(const Json &g) {
		const Json &e = g["ended_by_forfeit"];
		const int out = (int)e["seat"].num(-1), win = (int)e["winner"].num(-1);
		std::vector<SdlFrontend::Standing> rows;
		for (size_t i = 0; i < _names.size(); i++) {
			PInfo pi = readPlayer(i);
			SdlFrontend::Standing st;
			st.name = _names[i];
			st.winner = (int)i == win;
			st.outOfTime = g["seats"][i]["forfeit"].boolean();
			for (int k = 0; k < 4; k++) st.pct[k] = !pi.ok ? 0 : pi.goal[k] <= 0 ? 100 : std::min(100, std::max(0, pi.stat[k] * 100 / pi.goal[k]));
			rows.push_back(st);
		}
		LOGI("online %d: game over: seat %d ran out of time, winner seat %d", _gid, out, win);
		_fe.gameOverScreen(win >= 0 && win < (int)_names.size() ? _names[win] : "NOBODY", std::max(1, (int)_vm->global(372).s()), rows,
		                   out >= 0 && out < (int)_names.size() ? _names[out] : "A PLAYER");
		throw OnlineLeave();
	}

	// While watching, only the stretches around the player's actions play at normal speed; idle time is skipped.
	void pace(const Seg &s, long poll) {
		const long kAfter = 90, kBefore = 20;   // game ticks (60 per second) kept after an action and before the next one
		long prev = -1000000, next = 1000000;
		if (_ei > 0) prev = s.ev[_ei - 1].poll;
		if (_ei < s.ev.size()) next = s.ev[_ei].poll;
		bool fast = !(poll - prev <= kAfter || next - poll <= kBefore);
		// Dialogue is never cut off: stay at normal speed (sound on) while a voice line plays, and while a text box is open
		// (that one for at most about six seconds, since the player may have sat on it far longer).
		bool box = !_vm->global(506).isZero();
		if (!box) _boxSince = -1; else if (_boxSince < 0) _boxSince = poll;
		if ((_h.speaking && _h.speaking()) || (box && poll - _boxSince < 360)) { if (fast) _held++; fast = false; }
		if (_ei >= s.ev.size() && !s.ev.empty()) fast = false;   // after the last action: the week's end and recap play in full
		if (ceremony(poll)) fast = false;
		if (_skip) fast = true;
		if (fast != _fast) { _fast = fast; _fe.setTurbo(fast); if (_h.mute) _h.mute(fast); }
	}

	bool source(long poll, InputEvent &e, int &mx, int &my) {
		Seg &s = _mode == Resume ? _resume : _hist[_seg];
		if (_mode == Resume) {}
		else if (_watch && !_realtime) pace(s, poll);
		else if (!_watch) setFast(!ceremony(poll));
		while (_mi < s.mv.size() && s.mv[_mi].poll <= poll) { _px = s.mv[_mi].x; _py = s.mv[_mi].y; _mi++; }
		mx = _px; my = _py;
		if (getenv("JREPLAYLOG") && poll % 300 == 0) LOGI("replay seg %zu poll %ld: event %zu/%zu at %ld, end %ld, fast %d, speaking %d, box %d", _seg + 1, poll, _ei, s.ev.size(), _ei < s.ev.size() ? s.ev[_ei].poll : -1L, s.end, (int)_fast, _h.speaking ? (int)_h.speaking() : -1, (int)!_vm->global(506).isZero());
		if (_ei < s.ev.size() && s.ev[_ei].poll == poll) {
			const Ev &v = s.ev[_ei++];
			e.type = v.type; e.message = v.msg; e.modifiers = v.mods; e.x = v.x; e.y = v.y;
			return true;
		}
		return false;
	}

	void tap(long poll, const InputEvent *e, int mx, int my) {
		if (_mode != Live) return;
		if (e) _liveSeg.ev.push_back({poll, e->type, e->message, e->modifiers, e->x, e->y});
		if (mx != _px || my != _py) { _liveSeg.mv.push_back({poll, mx, my}); _px = mx; _py = my; }
	}

	// The name of the dialog on screen ("select3" = goal setting), or empty.
	std::string dialogName() {
		Value d = _vm->global(502);
		if (d.isZero()) return std::string();
		Obj *o = _vm->objectAt(d);
		return o && o->props.size() > 3 ? _vm->readString(o->props[3]) : std::string();
	}

	// ---------- the unseen run-up to each goal screen ----------
	// The lobby already fixed who plays and as whom, so the title, player-count and character screens are not part of
	// the game's record at all. Every client runs them itself before each setup turn (turbo, no drawing or sound, real
	// input ignored); they are deterministic, so all clients arrive at the same goal screen, and the turn log starts there.
	void startPre() {
		_mode = Pre;
		_auto.clear();
		_apx = 160; _apy = 100;
		_autoNext = 0;
		_preStart = _fe.polls();
		_sawDialog = _seg > 0;
		_fe.setInputSource([this](long, InputEvent &e, int &mx, int &my) {
			mx = _apx; my = _apy;
			if (_auto.empty()) return false;
			e = _auto.front();
			_auto.erase(_auto.begin());
			return true;
		});
		_fe.setTurbo(true);
		if (_h.mute) _h.mute(true);
	}

	void click(int x, int y) {
		_apx = x; _apy = y;
		InputEvent e;
		e.type = 1; e.x = x; e.y = y;
		_auto.push_back(e);
		e.type = 2;
		_auto.push_back(e);
	}

	void prePoll(long poll) {
		std::string name = dialogName();
		if (name == "select3") {   // at goal selection: from here on it is a recorded turn
			LOGI("online %d: setup %zu: unseen steps done (%ld polls)", _gid, _seg + 1, poll - _preStart);
			_fe.setInputSource(nullptr);
			_fe.setTurbo(false);
			if (_h.mute) _h.mute(false);
			_fe.flushInput();
			_inGoals = true;
			enterMode();
			return;
		}
		if (poll > _preStart + 4000) fail("The game setup did not start correctly.");
		if (!_auto.empty() || poll < _autoNext) return;
		int n = (int)_names.size();
		if (name.rfind("select", 0) != 0) {   // not a setup screen yet: the opening credits are running, and a click skips them
			if (!_sawDialog) { click(160, 100); _autoNext = poll + 90; }
			return;
		}
		_sawDialog = true;
		if (name == "select1") click(160, 70);                              // Play Game
		else if (name == "select1b") click(101 + 40 * (n - 1), 111);       // number of players
		else if (name == "select2") {                                        // this player's character
			int p = _vm->global(507).s();
			if (p < 0 || p >= n) return;
			click(95 + 46 * (_h.avatars[p] & 3), 160);
		}
		else return;
		_autoNext = poll + 40;   // give the screen time to react before the next click
	}

	void hook(long poll) {
		if (_mode == None) beginSegment();
		if (_mode == Pre) { prePoll(poll); return; }
		if (_mode == Replay && _liveWatch) livePull(poll);
		if (_mode == Live) flushOut(poll);
		if (_mode == Live && _seg >= _names.size() && !_winAnswered && !_vm->global(506).isZero() && winnerSeat() >= 0) {
			// The game asks the winner what to do with the remaining players (Continue / Restart / Quit). Online, the game ends
			// with this turn whatever is chosen, and Restart or Quit would break it: answer Continue. The click is real input,
			// so it is logged with the turn and replays identically everywhere.
			if (++_winWait > 40) { _winAnswered = true; _fe.injectClick(108, 108); LOGI("online %d: answered the remaining-players question with Continue", _gid); }
		}
		if (_mode == Resume && poll > _resumeUpto) goLive();
		if (_seg < _names.size()) {   // setup: each seat's turn ends when their goal screen closes
			bool goals = dialogName() == "select3";
			if (_inGoals && !goals) { _inGoals = false; endSegment(poll); return; }
			if (goals) _inGoals = true;
		} else {
			Value a = _vm->global(302);
			if (!a.isZero()) {
				if (_cur.isZero()) _cur = a;
				else if (a != _cur) { _cur = a; endSegment(poll); return; }
				_turnWeek = _vm->global(372).s();   // the week of the turn being played (the game-over screen names it)
			}
		}
		if (_mode == Replay && _seg < _hist.size() && poll > _hist[_seg].end + 1200)
			fail("The replay of a turn went out of step with the saved game.");
	}

	void endSegment(long poll) {
		if (_mode == Replay && _liveWatch) waitFinished();
		if (_mode == Live) stopOut();
		std::string h = digest();
		if (const char *dump = getenv("JONES_DUMP_GLOBALS")) {   // debugging a replay mismatch: the numbers the digest covers, per turn
			if (FILE *f = fopen(dump, "a")) {
				fprintf(f, "turn %zu poll %ld:", _seg + 1, poll);
				for (int i = 0; i < 700; i++) { Value v = _vm->global(i); if (v.seg == 0) fprintf(f, " %d=%u", i, (unsigned)v.off); }
				fprintf(f, "\n");
				fclose(f);
			}
		}
		if (const char *dump = getenv("JONES_DUMP_GOALS")) {   // debugging the bots: every player's goals and progress, per turn
			if (FILE *f = fopen(dump, "a")) {
				fprintf(f, "turn %zu week %d:", _seg + 1, _vm->global(372).s());
				for (size_t i = 0; i < _names.size(); i++) {
					PInfo pi = readPlayer(i);
					fprintf(f, " seat%zu %d/%d %d/%d %d/%d %d/%d", i, pi.stat[0], pi.goal[0], pi.stat[1], pi.goal[1], pi.stat[2], pi.goal[2], pi.stat[3], pi.goal[3]);
				}
				fprintf(f, "\n");
				fclose(f);
			}
		}
		if (_mode == Replay) {
			Seg &s = _hist[_seg];
			if (_watch) LOGI("online %d: replay of turn %zu kept %ld polls at normal speed for dialogue", _gid, _seg + 1, _held);
			_held = 0;
			if (poll != s.end || h != s.hash) {
				LOGW("online %d: turn %zu replay mismatch: ended at poll %ld (log %ld), state %s (log %s)", _gid, _seg + 1, poll, s.end, h.c_str(), s.hash.c_str());
				fail("A turn did not replay the same way here as it was played (different game files?).");
			}
		} else if (_mode == Live) {
			_liveSeg.end = poll;
			_liveSeg.hash = h;
			upload(poll, h, winnerSeat() >= 0);
			_hist.push_back(_liveSeg);
		}
		_seg++;
		if (getenv("JONES_TEST_WIN") && _seg == _names.size() + std::max(1, atoi(getenv("JONES_TEST_WIN"))) - 1) {   // test rig (same value on every client): seat 0 has every goal met from play turn n on (1 = from the start)
			try { Value p = _vm->send(_vm->exportOf(1, 2), "at", {I(0)}); for (const char *g : {"monGoal", "hapGoal", "eduGoal", "carGoal"}) _vm->send(p, g, {I(0)}); } catch (const VmError &) {}
		}
		int w = _seg > _names.size() ? winnerSeat() : -1;   // the winner's turn was the last one: the game is over
		if (w >= 0) {
			LOGI("online %d: game over after turn %zu, winner seat %d", _gid, _seg, w);
			{   // the final standings: every player's four goals, as the goal screen counts them
				std::vector<SdlFrontend::Standing> rows;
				for (size_t i = 0; i < _names.size(); i++) {
					PInfo pi = readPlayer(i);
					SdlFrontend::Standing st;
					st.name = _names[i];
					st.winner = (int)i == w;
					for (int g = 0; g < 4; g++) st.pct[g] = !pi.ok ? 0 : pi.goal[g] <= 0 ? 100 : std::min(100, std::max(0, pi.stat[g] * 100 / pi.goal[g]));
					rows.push_back(st);
				}
				if (_h.mute) _h.mute(false);
				_fe.gameOverScreen(_names[w], _turnWeek > 0 ? _turnWeek : _vm->global(372).s(), rows);
			}
			throw OnlineLeave();
		}
		if (_seg == _names.size()) _cur = _vm->global(302);   // play starts: follow the active player from here
		beginSegment();
	}
};

} // namespace jones
