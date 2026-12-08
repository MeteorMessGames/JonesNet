#include "updater.h"
#include "http.h"
#include "log.h"
#include "sha256.h"
#include "version.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <sys/stat.h>

#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#else
#include <unistd.h>
#endif

namespace jones {

static bool gDisabled = false;
bool updatesDisabled() { return gDisabled || (getenv("JONES_NO_UPDATE") && *getenv("JONES_NO_UPDATE") && *getenv("JONES_NO_UPDATE") != '0'); }
void disableUpdates() { gDisabled = true; }

std::string exeDir() {
#ifdef _WIN32
	wchar_t w[MAX_PATH];
	DWORD n = GetModuleFileNameW(nullptr, w, MAX_PATH);
	char buf[MAX_PATH * 3];
	int k = WideCharToMultiByte(CP_UTF8, 0, w, (int)n, buf, sizeof buf - 1, nullptr, nullptr);
	std::string p(buf, (size_t)std::max(0, k));
	size_t s = p.find_last_of("\\/");
	return s == std::string::npos ? std::string(".\\") : p.substr(0, s + 1);
#else
	char buf[4096];
	ssize_t n = readlink("/proc/self/exe", buf, sizeof buf - 1);
	if (n <= 0) return "./";
	std::string p(buf, (size_t)n);
	return p.substr(0, p.rfind('/') + 1);
#endif
}

// The program's own path, taken at start: once an install has moved the running file aside, asking the system
// again would give the old copy's new name.
static std::string gExe;
static std::string exePathNow() {
#ifdef _WIN32
	wchar_t w[MAX_PATH];
	DWORD n = GetModuleFileNameW(nullptr, w, MAX_PATH);
	char buf[MAX_PATH * 3];
	int k = WideCharToMultiByte(CP_UTF8, 0, w, (int)n, buf, sizeof buf - 1, nullptr, nullptr);
	return k > 0 ? std::string(buf, (size_t)k) : exeDir() + "jones.exe";
#else
	char buf[4096];
	ssize_t n = readlink("/proc/self/exe", buf, sizeof buf - 1);
	return n > 0 ? std::string(buf, (size_t)n) : std::string("./jones");
#endif
}
static std::string exePath() { return gExe.empty() ? exePathNow() : gExe; }

static void makeDir(const std::string &d) {
#ifdef _WIN32
	_mkdir(d.c_str());
#else
	mkdir(d.c_str(), 0755);
#endif
}

static long long fileSize(const std::string &p) {
	struct stat st;
	return stat(p.c_str(), &st) == 0 ? (long long)st.st_size : -1;
}

static bool moveFile(const std::string &from, const std::string &to) {
#ifdef _WIN32
	return MoveFileExA(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED) != 0;
#else
	return rename(from.c_str(), to.c_str()) == 0;
#endif
}

std::vector<ReleaseNotes> parseNotes(const Json &arr) {
	std::vector<ReleaseNotes> out;
	for (size_t i = 0; i < arr.size(); i++) {
		ReleaseNotes n;
		n.version = arr[i]["version"].str();
		n.date = arr[i]["date"].str();
		for (size_t k = 0; k < arr[i]["items"].size(); k++) n.items.push_back(arr[i]["items"][k].str());
		if (!n.version.empty()) out.push_back(n);
	}
	return out;
}

UpdateInfo checkForUpdate(NetClient &net) {
	UpdateInfo u;
	if (!net.hasServer()) { u.error = "no server is set"; return u; }
	NetReply r = net.versionInfo();
	if (!r.ok) { u.error = r.message; LOGI("update check failed: %s", r.message.c_str()); return u; }
	const Json &j = r.json;
	u.ok = true;
	u.version = j["latest"]["version"].str();
	u.build = (int)j["latest"]["build"].num(0);
	u.replayRev = (int)j["latest"]["replay_rev"].num(1);
	u.minOnline = (int)j["min_online_build"].num(0);
	for (size_t i = 0; i < j["files"].size(); i++) {
		const Json &f = j["files"][i];
		UpdateFile uf;
		uf.path = f["path"].str(); uf.sha256 = f["sha256"].str(); uf.url = f["url"].str();
		uf.size = (long long)f["size"].num(0);
		uf.exec = f["exec"].boolean();
		if (uf.path.empty() || uf.path.find_first_of("/\\") != std::string::npos || uf.path[0] == '.') continue;   // plain names only
		u.files.push_back(uf);
	}
	u.notes = parseNotes(j["notes"]);
	LOGI("update check: this is %s (build %d), newest %s (build %d), online needs build %d", JONES_VERSION, JONES_BUILD, u.version.c_str(), u.build, u.minOnline);
	return u;
}

bool downloadUpdate(NetClient &net, const UpdateInfo &u, const std::function<void(long long, long long)> &progress,
                    const std::atomic<bool> &cancel, std::string &error) {
	const std::string dir = exeDir() + "update", rel = dir + "/" + std::to_string(u.build);
	makeDir(dir);
	makeDir(rel);
	long long total = 0, done = 0;
	for (auto &f : u.files) total += f.size;
	// The API base ends in .../jones; file urls start with /api/v1.
	const std::string base = net.baseUrl();
	for (auto &f : u.files) {
		const std::string part = rel + "/" + f.path;
		long long have = std::max(0LL, fileSize(part));
		if (have > f.size) { remove(part.c_str()); have = 0; }
		if (have == f.size && sha256File(part) == f.sha256) { done += have; progress(done, total); continue; }   // already here
		if (have == f.size) { remove(part.c_str()); have = 0; }
		done += have;
		FILE *out = fopen(part.c_str(), have ? "ab" : "wb");
		if (!out) { error = "cannot write " + part; return false; }
		int failures = 0;
		while (have < f.size) {
			if (cancel) { fclose(out); error = "cancelled"; return false; }
			const long long want = std::min(f.size - have, 256LL * 1024);
			HttpRequest rq;
			rq.url = base + f.url;
			rq.timeoutMs = 20000;
			rq.headers.push_back({"Range", "bytes=" + std::to_string(have) + "-" + std::to_string(have + want - 1)});
			rq.headers.push_back({"X-Jones-Build", std::to_string(JONES_BUILD)});
			HttpResponse rs = httpRequest(rq);
			if ((rs.status != 206 && rs.status != 200) || rs.body.empty()) {
				if (++failures >= 4) { fclose(out); error = rs.status ? "the server answered " + std::to_string(rs.status) : (rs.error.empty() ? "cannot reach the server" : rs.error); return false; }
				continue;
			}
			failures = 0;
			std::string chunk = rs.status == 200 ? rs.body.substr((size_t)std::min<long long>(have, (long long)rs.body.size())) : rs.body;   // a server without Range sends it all
			if ((long long)chunk.size() > f.size - have) chunk.resize((size_t)(f.size - have));
			if (fwrite(chunk.data(), 1, chunk.size(), out) != chunk.size()) { fclose(out); error = "the disk is full?"; return false; }
			have += (long long)chunk.size();
			done += (long long)chunk.size();
			progress(done, total);
		}
		fclose(out);
		std::string got = sha256File(part);
		if (got != f.sha256) {
			LOGW("update: %s failed its check (%s, expected %s)", f.path.c_str(), got.c_str(), f.sha256.c_str());
			remove(part.c_str());
			error = "the download was damaged (" + f.path + " failed its check)";
			return false;
		}
		LOGI("update: %s downloaded and checked (%lld bytes)", f.path.c_str(), f.size);
	}
	return true;
}

static void saveNotes(const UpdateInfo &u) {
	std::ofstream o(exeDir() + "update/notes.json");
	o << "[";
	for (size_t i = 0; i < u.notes.size(); i++) {
		const ReleaseNotes &n = u.notes[i];
		o << (i ? "," : "") << "{\"version\":" << Json::quote(n.version) << ",\"date\":" << Json::quote(n.date) << ",\"items\":[";
		for (size_t k = 0; k < n.items.size(); k++) o << (k ? "," : "") << Json::quote(n.items[k]);
		o << "]}";
	}
	o << "]";
}

std::vector<ReleaseNotes> savedNotes() {
	std::ifstream f(exeDir() + "update/notes.json");
	if (!f) return {};
	std::stringstream ss;
	ss << f.rdbuf();
	bool ok = false;
	Json j = Json::parse(ss.str(), &ok);
	return ok ? parseNotes(j) : std::vector<ReleaseNotes>();
}

bool installUpdate(const UpdateInfo &u, std::string &error) {
	const std::string here = exeDir(), rel = here + "update/" + std::to_string(u.build) + "/";
	std::vector<std::string> moved;   // files whose old copy now sits at *.old
	std::vector<std::string> placed;  // new files moved in
	auto rollback = [&]() {
		for (auto &p : placed) remove((here + p).c_str());
		for (auto &p : moved) moveFile(here + p + ".old", here + p);
	};
	for (auto &f : u.files) {
		if (sha256File(rel + f.path) != f.sha256) { rollback(); error = f.path + " is missing or damaged: download it again"; return false; }
		const std::string target = here + f.path;
		if (fileSize(target) >= 0) {
			remove((target + ".old").c_str());
			if (!moveFile(target, target + ".old")) { rollback(); error = "cannot move " + f.path + " aside (is it open?)"; return false; }
			moved.push_back(f.path);
		}
		if (!moveFile(rel + f.path, target)) { rollback(); error = "cannot put the new " + f.path + " in place"; return false; }
		placed.push_back(f.path);
#ifndef _WIN32
		if (f.exec || f.path == "jones") chmod(target.c_str(), 0755);
#endif
	}
	saveNotes(u);
	LOGI("update: version %s installed (%zu files)", u.version.c_str(), u.files.size());
	return true;
}

bool relaunch(int argc, char **argv) {
	std::vector<std::string> args;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--updated") && i + 1 < argc) { i++; continue; }
		args.push_back(argv[i]);
	}
	args.push_back("--updated");
	args.push_back(std::to_string(JONES_BUILD));
#ifdef _WIN32
	std::string cmd = "\"" + exePath() + "\"";
	for (auto &a : args) cmd += " \"" + a + "\"";
	STARTUPINFOA si = {};
	si.cb = sizeof si;
	PROCESS_INFORMATION pi = {};
	std::vector<char> line(cmd.begin(), cmd.end());
	line.push_back(0);
	if (!CreateProcessA(nullptr, line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) { LOGE("update: restart failed (error %lu)", GetLastError()); return false; }
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
	return true;
#else
	std::string exe = exePath();
	std::vector<char *> av;
	av.push_back(const_cast<char *>(exe.c_str()));
	for (auto &a : args) av.push_back(const_cast<char *>(a.c_str()));
	av.push_back(nullptr);
	execv(exe.c_str(), av.data());
	LOGE("update: restart failed");
	return false;
#endif
}

void updaterStartup() {
	gExe = exePathNow();
	LOGI("version %s (build %d, replay rules %d, %s)", JONES_VERSION, JONES_BUILD, JONES_REPLAY_REV, JONES_PLATFORM);
	const std::string here = exeDir();
	for (const char *n : {"jones.exe.old", "jones.old", "SDL2.dll.old"}) remove((here + n).c_str());
}

} // namespace jones
