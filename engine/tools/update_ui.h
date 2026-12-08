// The update screens and their order: offer (or "out of date" for online play) -> downloading -> installing ->
// restart -> What's new on the first start of the new version.
#pragma once
#include "sdl_frontend.h"
#include "updater.h"
#include <functional>

namespace jones {

struct UpdateUi {
	SdlFrontend &fe;
	NetClient &net;
	int argc;
	char **argv;
	std::function<void()> beforeRestart;   // save settings etc.; the program exits after it

	// Shows the offer. required: online play needs it (title "YOUR COPY IS OUT OF DATE", Later becomes Play offline).
	// Returns only if the player said later / offline, or the update failed and they gave up; otherwise restarts.
	void offer(const UpdateInfo &u, bool required);
	// Downloads, installs and restarts; on a problem shows the failure dialog (Try again / later). Returns on give-up.
	void run(const UpdateInfo &u);
	void whatsNew(const std::vector<ReleaseNotes> &notes);
};

} // namespace jones
