// Plain-text log (jones.log next to the program; the previous run is kept as jones.prev.log).
// Every line is flushed immediately so the tail survives a crash.
#pragma once
#include <string>

namespace jones {
namespace log {
void open(const std::string &path);                 // rotates an existing log to <name>.prev.log
void write(const char *level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void setContext(const std::string &what);           // "what the game is doing", shown in crash and stall reports
std::string context();
void beat();                                        // called whenever a frame is shown; feeds the stall watchdog
unsigned long long beats();
void installCrashHandlers();                        // SIGSEGV/SIGABRT/SIGFPE/SIGILL and std::terminate write a report
}
}
#define LOGI(...) ::jones::log::write("INFO", __VA_ARGS__)
#define LOGW(...) ::jones::log::write("WARN", __VA_ARGS__)
#define LOGE(...) ::jones::log::write("ERROR", __VA_ARGS__)
