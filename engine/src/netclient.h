// Client for the multiplayer server (accounts, lobby, matchmaking, chat). All calls block, so keep timeouts short.
#pragma once
#include <map>
#include "json.h"
#include "version.h"
#include <string>

namespace jones {

struct NetReply {
	bool ok = false;
	int status = 0;
	std::string message;   // human-readable failure ("Name already taken", "cannot reach the server", ...)
	Json json;
};

class NetClient {
public:
	explicit NetClient(std::string baseUrl = JONES_DEFAULT_SERVER) : _base(std::move(baseUrl)) {}
	const std::string &name() const { return _name; }
	const std::string &token() const { return _token; }
	int avatar() const { return _avatar; }                                // chosen character 0-3
	bool loggedIn() const { return !_token.empty(); }
	const std::string &baseUrl() const { return _base; }
	void setBase(const std::string &url) { _base = url; }
	bool hasServer() const { return !_base.empty(); }
	// Set when the server answered 426: this build is too old for online play (minOnline = the build it needs).
	bool updateRequired() const { return _updateRequired; }
	int minOnlineBuild() const { return _minOnline; }
	NetReply versionInfo();   // the newest release for this platform: {latest:{version,build,replay_rev}, min_online_build, files, notes}

	NetReply registerAccount(const std::string &name, const std::string &password, int avatar = 0);
	NetReply setAvatar(int avatar);
	NetReply login(const std::string &name, const std::string &password);
	NetReply resume(const std::string &name, const std::string &token);   // reuse a saved session
	void logout();

	NetReply createGame(const std::string &mode, int maxPlayers, bool friendsOnly = false);   // mode: "live" or "async"
	NetReply openGames();                                                 // games waiting for players
	NetReply myGames();
	NetReply game(int gid);
	NetReply join(int gid);
	NetReply leave(int gid);
	NetReply handshake(int gid);                                          // live games: get the play token every later call carries
	NetReply setReady(int gid, bool ready);
	NetReply start(int gid);
	NetReply turns(int gid, int since);                                   // {"turns":[...]} after turn number `since`
	NetReply postTurn(int gid, int baseSeq, const std::string &stateJson, const std::string &summaryJson, bool final = false);
	NetReply live(int gid, int baseSeq, int n, long upto, const std::string &logB64);   // live relay: one chunk of the active player's input
	NetReply chat(int gid, const std::string &text);
	NetReply events(int gid, int since, int waitSeconds, const std::string &kinds = "");   // {"events":[...], "game":{...}}; kinds: e.g. "chat,turn" (only those)
	NetReply matchEnter(int players, const std::string &mode = "live");   // wait for `players` others of the same mode ("live" or "async")
	NetReply friends();                                                   // {"friends":[], "incoming":[], "outgoing":[]} each {name, avatar}
	NetReply friendAdd(const std::string &name);                          // asks, or accepts if they already asked
	NetReply friendRemove(const std::string &name);                       // unfriend / decline / cancel
	NetReply invite(int gid, const std::string &name);
	NetReply invites();                                                   // {"invites":[{game, from, from_avatar}]}
	NetReply declineInvite(int gid);
	NetReply matchStatus();
	NetReply matchLeave();

private:
	NetReply call(const std::string &method, const std::string &path, const std::string &body = "", int timeoutMs = 8000);
	std::string _base, _name, _token;
	int _avatar = 0;
	std::map<int, std::string> _play;   // live game id -> play token
	bool _updateRequired = false;
	int _minOnline = 0;
};

} // namespace jones
