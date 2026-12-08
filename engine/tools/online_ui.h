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

// `persist` is called whenever savedName/savedToken change.
void onlineMenu(SdlFrontend &fe, OnlineSession &s, const std::function<void()> &persist);

} // namespace jones
