#include "netclient.h"
#include "version.h"
#include "log.h"
#include "http.h"
#include <cstdlib>

namespace jones {

NetReply NetClient::call(const std::string &method, const std::string &path, const std::string &body, int timeoutMs) {
	HttpRequest rq;
	rq.method = method;
	rq.url = _base + "/api/v1" + path;
	rq.body = body;
	rq.timeoutMs = timeoutMs;
	rq.headers.push_back({"Content-Type", "application/json"});
	rq.headers.push_back({"X-Jones-Build", std::to_string(JONES_BUILD)});
	if (const char *k = getenv("JONES_STANDIN_KEY")) rq.headers.push_back({"X-Jones-Standin", k});   // a stand-in bot's client, run by the server
	if (_base.empty()) { NetReply r; r.message = "no server is set (server= in jones.cfg)"; return r; }
	if (!_token.empty()) rq.headers.push_back({"Authorization", "Bearer " + _token});
	if (path.compare(0, 7, "/games/") == 0) {   // live games: every call about the game carries its play token
		auto it = _play.find(atoi(path.c_str() + 7));
		if (it != _play.end()) rq.headers.push_back({"X-Play-Token", it->second});
	}
	log::step((method + " " + path).c_str());
	HttpResponse rs = httpRequest(rq);
	log::step(nullptr);
	NetReply r;
	r.status = rs.status;
	if (rs.status == 0) { r.message = rs.error.empty() ? "cannot reach the server" : rs.error; return r; }
	bool parsed = false;
	r.json = Json::parse(rs.body, &parsed);
	r.ok = rs.status >= 200 && rs.status < 300 && parsed;
	if (!r.ok) {
		r.message = r.json["message"].str();
		if (r.message.empty()) r.message = "server error " + std::to_string(rs.status);
		if (rs.status == 426) { _updateRequired = true; _minOnline = (int)r.json["min_online_build"].num(0); }
	}
	return r;
}

static std::string creds(const std::string &name, const std::string &pw) {
	return "{\"name\":" + Json::quote(name) + ",\"password\":" + Json::quote(pw) + "}";
}

NetReply NetClient::registerAccount(const std::string &name, const std::string &password, int avatar) {
	_token.clear();
	std::string body = creds(name, password);
	body.insert(body.size() - 1, ",\"avatar\":" + std::to_string(avatar));
	NetReply r = call("POST", "/auth/register", body);
	if (r.ok) { _token = r.json["token"].str(); _name = r.json["name"].str(name); _avatar = (int)r.json["avatar"].num(avatar); }
	return r;
}

NetReply NetClient::setAvatar(int avatar) {
	NetReply r = call("POST", "/me/avatar", "{\"avatar\":" + std::to_string(avatar) + "}");
	if (r.ok) _avatar = (int)r.json["avatar"].num(avatar);
	return r;
}

NetReply NetClient::login(const std::string &name, const std::string &password) {
	_token.clear();
	NetReply r = call("POST", "/auth/login", creds(name, password));
	if (r.ok) { _token = r.json["token"].str(); _name = r.json["name"].str(name); _avatar = (int)r.json["avatar"].num(0); }
	return r;
}

NetReply NetClient::resume(const std::string &name, const std::string &token) {
	_token = token;
	NetReply r = call("GET", "/me");
	if (r.ok) { _name = r.json["name"].str(name); _avatar = (int)r.json["avatar"].num(0); }
	else _token.clear();
	return r;
}

void NetClient::logout() {
	if (!_token.empty()) call("POST", "/auth/logout", "{}", 4000);
	_token.clear();
	_name.clear();
}

NetReply NetClient::createGame(const std::string &mode, int maxPlayers, bool friendsOnly) {
	return call("POST", "/games", "{\"mode\":" + Json::quote(mode) + ",\"max_players\":" + std::to_string(maxPlayers) + (friendsOnly ? ",\"private\":true" : "") + ",\"replay_rev\":" + std::to_string(JONES_REPLAY_REV) + "}");
}
// The build goes along so the server can count versions in use (only totals are kept, see server/usage.py).
NetReply NetClient::versionInfo() { return call("GET", std::string("/version?platform=") + JONES_PLATFORM + "&build=" + std::to_string(JONES_BUILD), "", 6000); }
NetReply NetClient::openGames() { return call("GET", "/games?open=1"); }
NetReply NetClient::myGames() { return call("GET", "/games"); }
NetReply NetClient::game(int gid) { return call("GET", "/games/" + std::to_string(gid)); }
NetReply NetClient::join(int gid) { return call("POST", "/games/" + std::to_string(gid) + "/join", "{}"); }
NetReply NetClient::leave(int gid) { return call("POST", "/games/" + std::to_string(gid) + "/leave", "{}"); }
NetReply NetClient::setReady(int gid, bool ready) { return call("POST", "/games/" + std::to_string(gid) + "/ready", std::string("{\"ready\":") + (ready ? "true" : "false") + "}"); }
NetReply NetClient::start(int gid) { return call("POST", "/games/" + std::to_string(gid) + "/start", "{}"); }
NetReply NetClient::handshake(int gid) {
	NetReply r = call("POST", "/games/" + std::to_string(gid) + "/handshake");
	if (r.ok) _play[gid] = r.json["play_token"].str();
	return r;
}
NetReply NetClient::turns(int gid, int since) { return call("GET", "/games/" + std::to_string(gid) + "/turns?since=" + std::to_string(since), "", 15000); }
NetReply NetClient::postTurn(int gid, int baseSeq, const std::string &stateJson, const std::string &summaryJson, bool final) {
	return call("POST", "/games/" + std::to_string(gid) + "/turns",
	            "{\"base_seq\":" + std::to_string(baseSeq) + ",\"state\":" + stateJson + ",\"summary\":" + summaryJson + (final ? ",\"final\":true" : "") + "}", 30000);
}
NetReply NetClient::chat(int gid, const std::string &text) { return call("POST", "/games/" + std::to_string(gid) + "/chat", "{\"text\":" + Json::quote(text) + "}"); }
NetReply NetClient::live(int gid, int baseSeq, int n, long upto, const std::string &logB64) {
	return call("POST", "/games/" + std::to_string(gid) + "/live", "{\"base_seq\":" + std::to_string(baseSeq) + ",\"n\":" + std::to_string(n) + ",\"upto\":" + std::to_string(upto) + ",\"log\":" + Json::quote(logB64) + "}", 6000);
}

NetReply NetClient::events(int gid, int since, int waitSeconds, const std::string &kinds) {
	return call("GET", "/games/" + std::to_string(gid) + "/events?since=" + std::to_string(since) + "&wait=" + std::to_string(waitSeconds)
	                   + (kinds.empty() ? "" : "&kinds=" + kinds), "", 8000 + waitSeconds * 1000);
}
NetReply NetClient::matchEnter(int players, const std::string &mode) { return call("POST", "/matchmaking/enter", "{\"want_players\":" + std::to_string(players) + ",\"mode\":" + Json::quote(mode) + ",\"replay_rev\":" + std::to_string(JONES_REPLAY_REV) + "}"); }
static std::string nameBody(const std::string &n) { return "{\"name\":" + Json::quote(n) + "}"; }
NetReply NetClient::friends() { return call("GET", "/friends"); }
NetReply NetClient::friendAdd(const std::string &name) { return call("POST", "/friends/add", nameBody(name)); }
NetReply NetClient::friendRemove(const std::string &name) { return call("POST", "/friends/remove", nameBody(name)); }
NetReply NetClient::invite(int gid, const std::string &name) { return call("POST", "/games/" + std::to_string(gid) + "/invite", nameBody(name)); }
NetReply NetClient::invites() { return call("GET", "/invites"); }
NetReply NetClient::declineInvite(int gid) { return call("POST", "/games/" + std::to_string(gid) + "/decline", "{}"); }
NetReply NetClient::matchStatus() { return call("GET", "/matchmaking/status"); }
NetReply NetClient::matchLeave() { return call("POST", "/matchmaking/leave", "{}"); }

} // namespace jones
