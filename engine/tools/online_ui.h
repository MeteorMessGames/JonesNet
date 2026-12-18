// Online page of the Esc menu: account sign-up and login, hosting and joining games, matchmaking, lobby chat.
#pragma once
#include "netclient.h"
#include "sdl_frontend.h"
#include <functional>
#include <string>
#include <vector>

namespace jones {

struct OnlineSession {
	NetClient net;
	int gid = 0;                       // the game whose lobby/chat is open (0 = none)
	int lastEvent = 0;
	bool watchAll = false;             // Play was chosen as "watch from the start": every move is shown, turn by turn
	int playGid = 0;                   // set when the player chose Play: the menus close and the host starts the game
	std::vector<std::string> chat;     // formatted chat lines for the open game
	Json game;                         // latest game view
	Json match;                        // latest matchmaking status
	std::string savedName, savedToken; // persisted in jones.cfg so the next run can resume
	explicit OnlineSession(const std::string &url) : net(url) {}
};

std::vector<int> seatAvatars(const Json &seats);   // the character each seat plays (duplicates get the next free one)

// The reconnect screen (the store's computer, SdlFrontend::reconnectScreen), shown at start when this copy's last live
// game is still on (or has just ended): who it is with, what has become of this player's seat (held for N seconds, a bot playing) and Reconnect / Not now, or
// Continue for a finished game. view: the game's view (NetClient::game); fetch (optional) gets a fresh one every few
// seconds. Returns 0 Reconnect, 1 Not now, 2 the game is over.
int reconnectOffer(SdlFrontend &fe, const Json &view, const std::function<NetReply()> &fetch);

// `persist` is called whenever savedName/savedToken change.
void onlineMenu(SdlFrontend &fe, OnlineSession &s, const std::function<void()> &persist);

} // namespace jones
