#include "log.h"
#include <atomic>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <cstring>
#include <exception>
#include <thread>
#ifdef __GLIBC__
#include <execinfo.h>
#endif

namespace jones {
namespace log {
namespace {
FILE *gFile = nullptr;
std::atomic<unsigned long long> gBeats{0};
std::string gContext;
char gCtxBuf[256] = "";   // copy readable from a signal handler
std::string gPath;

void stamp(char *b, size_t n) {
	std::time_t t = std::time(nullptr);
	std::strftime(b, n, "%Y-%m-%d %H:%M:%S", std::localtime(&t));
}

void crash(const char *why) {
	if (gFile) {
		char ts[32];
		stamp(ts, sizeof ts);
		fprintf(gFile, "%s FATAL %s (frames shown: %llu) context: %s\n", ts, why, (unsigned long long)gBeats.load(), gCtxBuf);
		fflush(gFile);
#ifdef __GLIBC__
		void *bt[40];
		int n = backtrace(bt, 40);
		backtrace_symbols_fd(bt, n, fileno(gFile));   // raw addresses: resolve with addr2line -e <binary>
#endif
	}
}

void onSignal(int sig) {
	const char *n = sig == SIGSEGV ? "segmentation fault" : sig == SIGABRT ? "abort" : sig == SIGFPE ? "arithmetic error" : "illegal instruction";
	crash(n);
	std::signal(sig, SIG_DFL);
	std::raise(sig);
}

void onTerminate() {
	const char *what = "uncaught exception";
	try { if (auto p = std::current_exception()) std::rethrow_exception(p); }
	catch (const std::exception &e) { static char b[300]; snprintf(b, sizeof b, "uncaught exception: %s", e.what()); what = b; }
	catch (...) {}
	crash(what);
	std::abort();
}
} // namespace

static std::atomic<std::thread::id> gMainThread{};
void open(const std::string &path) {
	gMainThread = std::this_thread::get_id();
	gPath = path;
	std::string prev = path;
	size_t dot = prev.rfind(".log");
	prev = dot == std::string::npos ? prev + ".prev" : prev.substr(0, dot) + ".prev.log";
	std::remove(prev.c_str());
	std::rename(path.c_str(), prev.c_str());
	gFile = fopen(path.c_str(), "w");
}

void write(const char *level, const char *fmt, ...) {
	if (!gFile) return;
	char line[1024], ts[32];
	stamp(ts, sizeof ts);
	int n = snprintf(line, sizeof line, "%s %-5s ", ts, level);
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line + n, sizeof line - n - 2, fmt, ap);
	va_end(ap);
	size_t len = strlen(line);
	line[len] = '\n'; line[len + 1] = 0;
	fputs(line, gFile);   // one call per line keeps lines from interleaving across threads
	fflush(gFile);
}

void setContext(const std::string &what) {
	gContext = what;
	snprintf(gCtxBuf, sizeof gCtxBuf, "%s", what.c_str());
}
std::string context() { return gCtxBuf; }
static char gStepBuf[160];
static std::atomic<bool> gStepOn{false};
static std::atomic<long long> gStepSince{0};
void step(const char *what) {   // only the thread that opened the log (the game's) is recorded: a stall is that thread's
	if (std::this_thread::get_id() != gMainThread.load()) return;
	if (!what) { gStepOn = false; return; }
	snprintf(gStepBuf, sizeof gStepBuf, "%s", what);
	gStepSince = (long long)time(nullptr);
	gStepOn = true;
}
std::string stepNow() {
	if (!gStepOn) return "the game's own code";
	char b[220];
	snprintf(b, sizeof b, "%s (for %llds)", gStepBuf, (long long)time(nullptr) - gStepSince.load());
	return b;
}
void beat() { gBeats++; }
unsigned long long beats() { return gBeats.load(); }

void installCrashHandlers() {
	std::signal(SIGSEGV, onSignal);
	std::signal(SIGABRT, onSignal);
	std::signal(SIGFPE, onSignal);
	std::signal(SIGILL, onSignal);
	std::set_terminate(onTerminate);
}

} // namespace log
} // namespace jones
