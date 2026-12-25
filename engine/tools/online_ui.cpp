#include "online_ui.h"
#include "log.h"
#include <SDL.h>

namespace jones {
namespace {

using Acts = std::vector<std::function<bool(int)>>;

struct Page {
	SdlFrontend &fe;
	void run(const char *title, const std::function<void(std::vector<MenuRow> &, Acts &)> &fill, const std::function<int()> &tick = nullptr) {
		Acts acts;
		fe.menu(title, [&](std::vector<MenuRow> &r) {
			r.clear(); acts.clear();
			fill(r, acts);
		}, [&](int row, int delta) { return row >= 0 && row < (int)acts.size() && acts[row] ? acts[row](delta) : false; }, tick);
	}
};

void head(std::vector<MenuRow> &r, Acts &a, const std::string &text) { r.push_back({text, "", false}); a.push_back(nullptr); }
void item(std::vector<MenuRow> &r, Acts &a, const std::string &label, const std::string &value, bool on, std::function<bool(int)> f) {
	r.push_back({label, value, on && f != nullptr}); a.push_back(std::move(f));
}

// Splits "NAME: text" into lines that fit the menu width (about 42 characters).
void wrapInto(std::vector<std::string> &out, const std::string &s) {
	const size_t w = 36;
	size_t pos = 0;
	bool first = true;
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

} // namespace

// One character per seat: the chosen avatar, or the next free one if two players chose the same.
std::vector<int> seatAvatars(const Json &seats) {
	std::vector<int> out;
	bool used[4] = {};
	for (size_t i = 0; i < seats.size(); i++) {
		int a = seats[i]["avatar"].num(0) & 3;
		for (int k = 0; k < 4 && used[a]; k++) a = (a + 1) & 3;
		used[a] = true;
		out.push_back(a);
	}
	return out;
}

// A chess clock as the game page shows it: "6d 14h", "5h 12m", "12m".
static std::string clockLeft(long s) {
	const long d = s / 86400, h = s % 86400 / 3600, m = s % 3600 / 60;
	if (d > 0) return std::to_string(d) + "d " + std::to_string(h) + "h";
	if (h > 0) return std::to_string(h) + "h " + std::to_string(m) + "m";
	return std::to_string(std::max(0L, m)) + "m";
}

int reconnectOffer(SdlFrontend &fe, const Json &view, const std::function<NetReply()> &fetch) {
	Json g = view;
	uint64_t fetched = SDL_GetTicks64(), lastTry = fetched;
	bool over = false;
	auto up = [](std::string t) { for (auto &c : t) c = (char)toupper((unsigned char)c); return t; };
	int r = fe.reconnectScreen([&](SdlFrontend::ReconnectState &st) {
		uint64_t now = SDL_GetTicks64();
		if (fetch && now - lastTry >= 3000) {   // the seats change as the others play on
			lastTry = now;
			NetReply n = fetch();
			if (n.ok) { g = n.json; fetched = now; }
		}
		over = g["status"].str() == "done";
		const int my = g["my_seat"].num(-1), turn = g["turn_seat"].num(-1), wait = g["standin_wait"].num(60);
		const Json &seats = g["seats"];
		const Json &me = seats[(size_t)std::max(0, my)];
		std::vector<std::string> others;
		for (size_t i = 0; i < seats.size(); i++) if ((int)i != my) others.push_back(up(seats[i]["name"].str()));
		std::string with;
		for (size_t i = 0; i < others.size(); i++) with += (i ? (i + 1 == others.size() ? " AND " : ", ") : "") + others[i];
		auto line = [&](const std::string &tail) {   // with the others' names when it fits on the screen (50 letters)
			std::string l = "YOUR LIVE GAME WITH " + with + " " + tail;
			return l.size() <= 50 && !with.empty() ? l : "YOUR LIVE GAME " + tail;
		};
		if (over) {
			st.glass1 = "GAME"; st.glass2 = "OVER";
			st.line = line("HAS ENDED");
			st.sub = "IT FINISHED WHILE YOU WERE AWAY";
			st.buttons = {"CONTINUE"};
			return;
		}
		st.line = line("IS STILL ON");
		st.buttons = {"RECONNECT", "NOT NOW"};
		if (me["standin"].boolean()) {
			st.glass1 = "AUTO"; st.glass2 = "PILOT";   // (short words: the glass text is sized to the longest)
			st.sub = "A BOT IS PLAYING FOR YOU UNTIL YOU COME BACK";
			return;
		}
		st.glass1 = "SIGNAL"; st.glass2 = "LOST";
		if (turn == my) {
			int left = std::max(0, wait - (int)me["away_for"].num(0) - (int)((now - fetched) / 1000));
			st.sub = left > 0 ? "YOUR PLACE IS HELD FOR " + std::to_string(left) + " MORE SECONDS" : "A BOT IS ABOUT TO PLAY FOR YOU";
		} else st.sub = "IF YOU ARE NOT BACK BY YOUR TURN, A BOT PLAYS IT";
	});
	if (over) return 2;
	return r == 0 ? 0 : 1;   // Esc: the last button, not now
}

void onlineMenu(SdlFrontend &fe, OnlineSession &s, const std::function<void()> &persist) {
	Page pg{fe};
	NetClient &net = s.net;
	std::string status;
	if (!net.loggedIn() && !s.savedToken.empty()) {
		NetReply r = net.resume(s.savedName, s.savedToken);
		if (!r.ok) { s.savedToken.clear(); persist(); status = r.status == 401 ? "Session expired: log in again" : r.message; }
	}

	auto signedIn = [&](const NetReply &r, const char *what) {
		if (r.ok) { s.savedName = net.name(); s.savedToken = net.token(); persist(); status = std::string(what) + " as " + net.name(); }
		else status = r.message;
	};
	auto account = [&](bool create) {
		// One dialog with every box; problems are shown in it and the boxes keep what was typed.
		std::vector<SdlFrontend::FormField> f;
		f.push_back({"NAME (3-20 LETTERS, DIGITS, _ -)", s.savedName, false, 20});
		f.push_back({create ? "PASSWORD (8 OR MORE CHARACTERS)" : "PASSWORD", "", true, 128});
		if (create) f.push_back({"TYPE THE PASSWORD AGAIN", "", true, 128});
		std::string msg;
		int av = -1, bad = 0;
		for (;;) {
			if (fe.form(create ? "CREATE ACCOUNT" : "LOG IN", f, {create ? "CREATE ACCOUNT" : "LOG IN", "CANCEL"}, msg, bad) != 0) return;
			const std::string &name = f[0].value, &pw = f[1].value;
			if (name.size() < 3) { msg = "The name is too short"; bad = 0; continue; }
			if (create && pw.size() < 8) { msg = "The password is too short"; bad = 1; continue; }
			if (create && f[2].value != pw) { msg = "The passwords did not match"; f[1].value.clear(); f[2].value.clear(); bad = 1; continue; }
			if (create && av < 0) { av = fe.pickAvatar("YOUR CHARACTER", 0); if (av < 0) { av = -1; continue; } }
			NetReply r = create ? net.registerAccount(name, pw, av) : net.login(name, pw);
			LOGI("online: %s %s -> %s", create ? "register" : "login", name.c_str(), r.ok ? "ok" : r.message.c_str());
			if (!r.ok) { msg = r.message; bad = create ? 0 : 1; if (!create) f[1].value.clear(); continue; }
			signedIn(r, create ? "Account created, signed in" : "Signed in");
			return;
		}
	};

	// ---- lobby / chat for one game ----
	std::function<void(int)> invitePage;   // defined below; the lobby offers it
	auto lobby = [&](int gid) {
		if (s.gid != gid) { s.gid = gid; s.lastEvent = 0; s.chat.clear(); s.game = Json(); }
		auto poll = [&](int wait) {
			NetReply r = net.events(gid, s.lastEvent, wait);
			if (!r.ok) { status = r.message; return false; }
			bool changed = false;
			const Json &evs = r.json["events"];
			for (size_t i = 0; i < evs.size(); i++) {
				const Json &e = evs[i];
				s.lastEvent = std::max(s.lastEvent, e["id"].num());
				if (e["kind"].str() == "chat") { wrapInto(s.chat, e["data"]["name"].str() + ": " + e["data"]["text"].str()); changed = true; }
				else changed = true;
			}
			if (!r.json["game"].isNull()) { s.game = r.json["game"]; changed = true; }
			while (s.chat.size() > 60) s.chat.erase(s.chat.begin());
			return changed;
		};
		// A live game goes straight in for every player when the host starts it (and when its lobby is opened while it
		// is on): the turns stream to all clients, so everyone plays the same game from the start, in step.
		auto liveStarted = [&]() {
			const Json &g = s.game;
			if (g["mode"].str() != "live" || g["status"].str() != "active" || g["my_seat"].num(-1) < 0) return false;
			s.watchAll = false; s.playGid = gid;
			return true;
		};
		{   // live games: shake hands first so the server accepts our ready/chat/event calls
			NetReply g = net.game(gid);
			if (g.ok) {
				s.game = g.json;
				if (g.json["mode"].str() == "live") {
					NetReply h = net.handshake(gid);
					if (!h.ok) status = h.message;
				}
			} else status = g.message;
		}
		poll(0);
		uint64_t lastPoll = SDL_GetTicks64();
		pg.run("GAME LOBBY", [&](std::vector<MenuRow> &r, Acts &a) {
			const Json &g = s.game;
			bool live = g["mode"].str() == "live";
			std::string st = g["status"].str();
			int mySeat = g["my_seat"].num(-1);
			size_t players = g["seats"].size();
			head(r, a, std::string(live ? "Live game" : "Take-a-turn game") + "  " + std::to_string(players) + " of " + std::to_string(g["max_players"].num()) + " players");
			{
				std::vector<int> av = seatAvatars(g["seats"]);
				for (size_t i = 0; i < players; i++) {
					const Json &p = g["seats"][i];
					std::string right = p["ready"].boolean() ? "ready" : (p["online"].boolean() ? (live ? "not ready" : "") : "away");
					if (!live && st != "lobby" && p["forfeit"].boolean()) right = "out of time";   // take-a-turn chess clock
					else if (!live && st == "active" && p["clock_left"].num(-1) >= 0) right = clockLeft((long)p["clock_left"].num()) + " left";
					MenuRow c{p["name"].str(), right, false, av[i]};
					r.push_back(c); a.push_back(nullptr);
				}
			}
			item(r, a, "Send message ...", "", true, [&](int) {
				std::string text;
				if (fe.prompt("CHAT", "Message (200 characters at most)", text, false, 200) && !text.empty()) {
					NetReply c = net.chat(gid, text);
					if (!c.ok) status = c.message; else poll(0);
				}
				return false;
			});
			if (st == "lobby") {
				bool me = false;
				for (size_t i = 0; i < players; i++) if ((int)i == mySeat) me = g["seats"][i]["ready"].boolean();
				if (live) item(r, a, me ? "Ready (click to change)" : "Not ready (click to change)", "", true, [&, me](int) { NetReply x = net.setReady(gid, !me); if (!x.ok) status = x.message; else poll(0); return false; });
				item(r, a, "Start game", mySeat == 0 ? (players < 2 ? "needs 2 players" : "") : "host only", mySeat == 0 && players >= 2, [&](int) {
					NetReply x = net.start(gid);
					status = x.ok ? "Game started" : x.message;
					poll(0);
					return liveStarted();   // a live game: straight in
				});
				if (g["private"].boolean())   // an open game: anyone joins from the list, so no invitations
					item(r, a, "Invite a friend ...", "", true, [&](int) { invitePage(gid); poll(0); return false; });
				item(r, a, "Leave game", "", true, [&](int) { NetReply x = net.leave(gid); if (x.ok) { s.gid = 0; return true; } status = x.message; return false; });
			} else if (live && st == "active") {
				head(r, a, "The game has started ...");   // (the tick takes every player in at once: no choice to make)
			} else if (st == "active" || st == "done") {
				if (st == "active") item(r, a, live ? (g["turn_seat"].num(-1) == mySeat ? "Play - it is your turn" : "Play live") : g["turn_seat"].num(-1) == mySeat ? "Play - it is your turn" : "Play / watch", "", mySeat >= 0, [&](int) { s.watchAll = false; s.playGid = gid; return true; });
				item(r, a, "Watch the game from the start", "", mySeat >= 0, [&](int) { s.watchAll = true; s.playGid = gid; return true; });
			}
			head(r, a, "Chat");
			size_t from = s.chat.size() > 8 ? s.chat.size() - 8 : 0;
			for (size_t i = from; i < s.chat.size(); i++) head(r, a, "  " + s.chat[i]);
			if (!status.empty()) head(r, a, status);
			item(r, a, "Back", "", true, [](int) { return true; });
		}, [&]() -> int {
			if (liveStarted()) return 2;
			if (SDL_GetTicks64() - lastPoll < 2000) return 0;
			lastPoll = SDL_GetTicks64();
			bool changed = poll(0);
			if (liveStarted()) return 2;
			return changed ? 1 : 0;
		});
	};

	auto hostPage = [&]() {
		bool live = true, friendsOnly = false;
		int players = 2;
		int created = 0;
		pg.run("HOST A GAME", [&](std::vector<MenuRow> &r, Acts &a) {
			item(r, a, "Mode", live ? "Live (play together now)" : "Take-a-turn (play any time)", true, [&](int) { live = !live; return false; });
			item(r, a, "Players", std::to_string(players), true, [&](int d) { players = players + d; if (players > 4) players = 2; if (players < 2) players = 4; return false; });
			item(r, a, "Who can join", friendsOnly ? "Invited friends only" : "Anyone", true, [&](int) { friendsOnly = !friendsOnly; return false; });
			item(r, a, "Create game", "", true, [&](int) {
				NetReply x = net.createGame(live ? "live" : "async", players, friendsOnly);
				if (!x.ok) { status = x.message; return false; }
				created = x.json["id"].num();
				return true;
			});
			item(r, a, "Back", "", true, [](int) { return true; });
		});
		if (created) lobby(created);
		if (s.playGid) return;
	};

	auto gamesPage = [&](bool open) {
		NetReply x = open ? net.openGames() : net.myGames();
		if (!x.ok) { status = x.message; return; }
		Json games = x.json["games"];
		int chosen = 0;
		pg.run(open ? "OPEN GAMES" : "MY GAMES", [&](std::vector<MenuRow> &r, Acts &a) {
			if (games.size() == 0) head(r, a, open ? "No games are waiting for players" : "You are not in any games");
			for (size_t i = 0; i < games.size(); i++) {
				const Json &g = games[i];
				std::string host = g["seats"][(size_t)0]["name"].str();
				std::string right = std::to_string(g["seats"].size()) + "/" + std::to_string(g["max_players"].num()) + " " + g["status"].str();
				const Json &me = g["seats"][(size_t)std::max(0, (int)g["my_seat"].num(-1))];   // take-a-turn: my chess clock, for the whole game
				if (!open && g["my_seat"].num(-1) >= 0 && g["status"].str() == "active" && me["forfeit"].boolean()) right = "out of time";
				else if (!open && g["my_seat"].num(-1) >= 0 && g["status"].str() == "active" && me["clock_left"].num(-1) >= 0)
					right = clockLeft((long)me["clock_left"].num()) + " left" + (g["turn_seat"].num(-1) == g["my_seat"].num(-1) ? ", your turn" : "");
				item(r, a, host + (g["mode"].str() == "live" ? "  live" : "  turns"), right, true, [&, i](int) {
					int gid = games[i]["id"].num();
					if (open) { NetReply j = net.join(gid); if (!j.ok) { status = j.message; return false; } }
					chosen = gid;
					return true;
				});
			}
			item(r, a, "Back", "", true, [](int) { return true; });
		});
		if (chosen) lobby(chosen);
	};

	// Searching for players: the player count and mode are chosen first. Take-a-turn searches stay on the server for days,
	// so the player can leave this screen and the match shows up on the JonesNet page when it is found.
	auto refreshMatch = [&]() { NetReply m = net.matchStatus(); s.match = m.ok ? m.json : Json(); };
	auto searchPage = [&]() {
		bool live = false;
		int want = 2;
		int matched = 0;
		pg.run("FIND PLAYERS", [&](std::vector<MenuRow> &r, Acts &a) {
			item(r, a, "Game type", live ? "Live (play together now)" : "Take-a-turn (play any time)", true, [&](int) { live = !live; return false; });
			item(r, a, "Players wanted", std::to_string(want) + " (you and " + std::to_string(want - 1) + " more)", true, [&](int d) { want += d; if (want > 4) want = 2; if (want < 2) want = 4; return false; });
			item(r, a, "Start searching", "", true, [&](int) {
				NetReply x = net.matchEnter(want, live ? "live" : "async");
				if (!x.ok) { status = x.message; return false; }
				s.match = x.json;
				if (x.json["state"].str() == "matched") { matched = x.json["game_id"].num(); return true; }
				if (!live) { status = "Searching for " + std::to_string(want) + " take-a-turn players. You can play something else: we'll tell you here when the game is ready."; return true; }
				return true;
			});
			item(r, a, "Back", "", true, [](int) { return true; });
		});
		if (matched) { net.matchLeave(); s.match = Json(); lobby(matched); return; }
		if (s.match["state"].str() == "queued" && s.match["mode"].str() == "live") {   // live: wait here for the opponents
			uint64_t last = SDL_GetTicks64();
			std::string line = "Looking for opponents ...";
			pg.run("FIND PLAYERS", [&](std::vector<MenuRow> &r, Acts &a) {
				head(r, a, line);
				item(r, a, "Cancel search", "", true, [&](int) { net.matchLeave(); s.match = Json(); return true; });
			}, [&]() -> int {
				if (SDL_GetTicks64() - last < 1500) return 0;
				last = SDL_GetTicks64();
				NetReply st = net.matchStatus();
				if (!st.ok) { line = st.message; return 1; }
				if (st.json["state"].str() == "matched") { matched = st.json["game_id"].num(); return 2; }
				line = "Found " + std::to_string(st.json["waiting"].num()) + " of " + std::to_string(st.json["want_players"].num()) + " players ...  waited " + std::to_string(st.json["waited"].num()) + " s";
				return 1;
			});
			if (matched) { net.matchLeave(); s.match = Json(); lobby(matched); }
		}
	};

	// ---- friends ----
	invitePage = [&](int gid) {
		NetReply f = net.friends();
		if (!f.ok) { status = f.message; return; }
		Json fr = f.json["friends"];
		pg.run("INVITE A FRIEND", [&](std::vector<MenuRow> &r, Acts &a) {
			if (fr.size() == 0) head(r, a, "No friends yet: add some on the Friends page");
			for (size_t i = 0; i < fr.size(); i++)
				item(r, a, fr[i]["name"].str(), "invite", true, [&, i](int) {
					NetReply x = net.invite(gid, fr[i]["name"].str());
					status = x.ok ? "Invited " + fr[i]["name"].str() : x.message;
					return x.ok;
				});
			item(r, a, "Back", "", true, [](int) { return true; });
		});
	};
	auto friendsPage = [&]() {
		for (bool again = true; again;) {
			again = false;
			NetReply f = net.friends();
			if (!f.ok) { status = f.message; return; }
			Json v = f.json;
			std::string msg;
			pg.run("FRIENDS", [&](std::vector<MenuRow> &r, Acts &a) {
				if (!msg.empty()) head(r, a, msg);
				if (v["incoming"].size()) head(r, a, "Wants to be your friend");
				for (size_t i = 0; i < v["incoming"].size(); i++) {
					std::string n = v["incoming"][i]["name"].str();
					item(r, a, n, "accept", true, [&, n](int) { NetReply x = net.friendAdd(n); if (x.ok) { v = x.json; msg = n + " is now your friend"; } else msg = x.message; return false; });
					item(r, a, "  not " + n, "decline", true, [&, n](int) { NetReply x = net.friendRemove(n); if (x.ok) v = x.json; else msg = x.message; return false; });
				}
				head(r, a, v["friends"].size() ? "Your friends (click to remove)" : "You have no friends yet");
				for (size_t i = 0; i < v["friends"].size(); i++) {
					std::string n = v["friends"][i]["name"].str();
					item(r, a, n, "", true, [&, n](int) { NetReply x = net.friendRemove(n); if (x.ok) { v = x.json; msg = n + " removed"; } else msg = x.message; return false; });
				}
				for (size_t i = 0; i < v["outgoing"].size(); i++) head(r, a, "Waiting for " + v["outgoing"][i]["name"].str() + " to accept");
				item(r, a, "Add a friend by name ...", "", true, [&](int) {
					std::string n;
					if (fe.prompt("ADD A FRIEND", "Their JonesNet name", n, false, 20) && !n.empty()) {
						NetReply x = net.friendAdd(n);
						if (x.ok) { v = x.json; msg = "Request sent to " + n; } else msg = x.message;
					}
					return false;
				});
				item(r, a, "Back", "", true, [](int) { return true; });
			});
		}
	};
	auto invitationsPage = [&]() {
		NetReply x = net.invites();
		if (!x.ok) { status = x.message; return; }
		Json inv = x.json["invites"];
		int chosen = 0;
		pg.run("INVITATIONS", [&](std::vector<MenuRow> &r, Acts &a) {
			if (inv.size() == 0) head(r, a, "No invitations");
			for (size_t i = 0; i < inv.size(); i++) {
				const Json &g = inv[i]["game"];
				item(r, a, "Join " + inv[i]["from"].str(), std::string(g["mode"].str() == "live" ? "live" : "turns") + " " + std::to_string(g["seats"].size()) + "/" + std::to_string(g["max_players"].num()), true, [&, i](int) {
					int gid = inv[i]["game"]["id"].num();
					NetReply j = net.join(gid);
					if (!j.ok) { status = j.message; return false; }
					chosen = gid;
					return true;
				});
				item(r, a, "  Decline", inv[i]["from"].str(), true, [&, i](int) { net.declineInvite(inv[i]["game"]["id"].num()); NetReply y = net.invites(); if (y.ok) inv = y.json["invites"]; return false; });
			}
			item(r, a, "Back", "", true, [](int) { return true; });
		});
		if (chosen) lobby(chosen);
	};

	pg.run("JONESNET", [&](std::vector<MenuRow> &r, Acts &a) {
		if (net.loggedIn()) { r.push_back(MenuRow{net.name(), "signed in", false, net.avatar() & 3}); a.push_back(nullptr); }
		else { fe.compactMenu(true); head(r, a, "Not signed in."); head(r, a, "An account lets you play online, chat and come back to your games."); }
		if (!status.empty()) head(r, a, status);
		if (!net.loggedIn()) {
			item(r, a, "Create account", "", true, [&](int) { account(true); return false; });
			item(r, a, "Log in", "", true, [&](int) { account(false); return false; });
		} else {
			item(r, a, "Host a game ...", "", true, [&](int) { hostPage(); return s.playGid != 0; });
			item(r, a, "Open games ...", "", true, [&](int) { gamesPage(true); return s.playGid != 0; });
			item(r, a, "My games ...", "", true, [&](int) { gamesPage(false); return s.playGid != 0; });
			refreshMatch();
			if (s.match["state"].str() == "matched") {
				item(r, a, "Your match is ready: open game", "", true, [&](int) { int g = s.match["game_id"].num(); net.matchLeave(); s.match = Json(); lobby(g); return s.playGid != 0; });
			} else if (s.match["state"].str() == "queued") {
				head(r, a, std::string("Searching: ") + std::to_string(s.match["want_players"].num()) + " players, " + (s.match["mode"].str() == "live" ? "live" : "take-a-turn"));
				item(r, a, "Stop searching", "", true, [&](int) { net.matchLeave(); s.match = Json(); return false; });
			} else {
				item(r, a, "Find players ...", "", true, [&](int) { searchPage(); return s.playGid != 0; });
			}
			item(r, a, "Friends ...", "", true, [&](int) { friendsPage(); return false; });
			{
				NetReply iv = net.invites();
				size_t n = iv.ok ? iv.json["invites"].size() : 0;
				if (n) item(r, a, "Invitations", std::to_string(n) + " waiting", true, [&](int) { invitationsPage(); return s.playGid != 0; });
			}
			if (s.gid) item(r, a, "Back to your game lobby", "", true, [&](int) { lobby(s.gid); return s.playGid != 0; });
			item(r, a, "Change character", "", true, [&](int) {
				int av = fe.pickAvatar("YOUR CHARACTER", net.avatar());
				if (av >= 0) { NetReply x = net.setAvatar(av); status = x.ok ? "Character changed" : x.message; }
				return false;
			});
			item(r, a, "Log out", "", true, [&](int) { net.logout(); s.savedToken.clear(); persist(); s.gid = 0; status = "Signed out"; return false; });
		}
		item(r, a, "Back", "", true, [](int) { return true; });
	});
}

} // namespace jones
