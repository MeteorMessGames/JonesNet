// Over-the-air updates: asks the server for the newest release, downloads its files next to the program (in parts,
// so a broken download resumes), checks each one's SHA-256, swaps them in and starts the new program.
#pragma once
#include "json.h"
#include "netclient.h"
#include "version.h"
#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace jones {

struct UpdateFile { std::string path, sha256, url; long long size = 0; bool exec = false; };
struct ReleaseNotes { std::string version, date; std::vector<std::string> items; };

struct UpdateInfo {
	bool ok = false;                 // the server answered
	std::string error;
	std::string version;             // newest release
	int build = 0, replayRev = 1, minOnline = 0;
	std::vector<UpdateFile> files;
	std::vector<ReleaseNotes> notes; // newest first
	bool newer() const { return ok && build > JONES_BUILD && !files.empty(); }
	bool required() const { return ok && minOnline > JONES_BUILD; }   // online play needs it
	const ReleaseNotes *notesFor(const std::string &v) const { for (auto &n : notes) if (n.version == v) return &n; return nullptr; }
};

UpdateInfo checkForUpdate(NetClient &net);

// Downloads every file of the release into update/<build>/. progress(done, total) runs often; set cancel to stop.
// Returns false with `error` set (a file that fails its check is deleted so the next try starts it again).
bool downloadUpdate(NetClient &net, const UpdateInfo &u, const std::function<void(long long, long long)> &progress,
                    const std::atomic<bool> &cancel, std::string &error);

// Moves the downloaded files over the program's own (the old ones are kept as *.old until the next start) and saves
// the release notes for the What's new page. On failure everything is put back.
bool installUpdate(const UpdateInfo &u, std::string &error);

// Starts the program again with the same arguments plus --updated <old build>. Returns false if it could not.
bool relaunch(int argc, char **argv);

// At start: removes *.old files left by the last install. Logs the version.
void updaterStartup();

// Notes saved by installUpdate (or the server's), for What's new.
std::vector<ReleaseNotes> savedNotes();
std::vector<ReleaseNotes> parseNotes(const Json &arr);

bool updatesDisabled();   // JONES_NO_UPDATE=1 or --no-update (test runs, development builds)
void disableUpdates();

std::string exeDir();     // folder of the running program, with a trailing separator

} // namespace jones
