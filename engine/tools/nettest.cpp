// nettest <server url> : exercises the client against a server (register, host, chat, events, leave).
#include "netclient.h"
#include <cstdio>
#include <ctime>
using namespace jones;
static int fails = 0;
#define CHECK(c, what) do { if (!(c)) { printf("FAIL: %s\n", what); fails++; } else printf("ok: %s\n", what); } while (0)
int main(int argc, char **argv) {
	NetClient a(argc > 1 ? argv[1] : "http://127.0.0.1:7790"), b(argc > 1 ? argv[1] : "http://127.0.0.1:7790");
	std::string suffix = std::to_string((long)time(nullptr) % 100000);
	NetReply r = a.registerAccount("na" + suffix, "password one");
	CHECK(r.ok && a.loggedIn(), "register a");
	r = a.registerAccount("na" + suffix, "password one");
	CHECK(!r.ok && !r.message.empty(), "duplicate name is refused with a message");
	CHECK(a.login("na" + suffix, "password one").ok, "login a");
	CHECK(!a.login("na" + suffix, "wrong password").ok, "wrong password refused");
	a.login("na" + suffix, "password one");
	CHECK(b.registerAccount("nb" + suffix, "password two").ok, "register b");
	r = a.createGame("async", 2);
	CHECK(r.ok, "host game");
	int gid = r.json["id"].num();
	r = b.openGames();
	bool found = false;
	for (size_t i = 0; r.ok && i < r.json["games"].size(); i++) found |= r.json["games"][i]["id"].num() == gid;
	CHECK(found, "b sees the open game");
	CHECK(b.join(gid).ok, "b joins");
	CHECK(a.chat(gid, "hello from a").ok, "chat send");
	r = b.events(gid, 0, 0);
	bool chat = false;
	for (size_t i = 0; r.ok && i < r.json["events"].size(); i++) chat |= r.json["events"][i]["kind"].str() == "chat" && r.json["events"][i]["data"]["text"].str() == "hello from a";
	CHECK(chat, "b receives the chat line");
	CHECK(b.resume("nb" + suffix, b.token()).ok, "resume session");
	// live game: nothing works until each side has shaken hands
	r = b.createGame("live", 2);
	int lg = r.json["id"].num();
	CHECK(a.join(lg).ok, "a joins live game");
	CHECK(!b.chat(lg, "too early").ok && b.chat(lg, "too early").status == 403, "chat refused before the handshake");
	CHECK(!a.setReady(lg, true).ok, "ready refused before the handshake");
	CHECK(b.handshake(lg).ok && a.handshake(lg).ok, "both shake hands");
	CHECK(b.chat(lg, "now it works").ok, "chat accepted after the handshake");
	CHECK(a.setReady(lg, true).ok, "ready accepted");
	CHECK(b.start(lg).ok, "host starts the live game");
	a.logout();
	CHECK(!a.loggedIn(), "logout");
	CHECK(!NetClient("http://127.0.0.1:1").openGames().ok, "unreachable server reports an error");
	printf(fails ? "%d FAILED\n" : "all passed\n", fails);
	return fails != 0;
}
