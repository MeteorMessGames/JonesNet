#include "http.h"

#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>

namespace jones {
namespace {
std::wstring wide(const std::string &s) {
	if (s.empty()) return L"";
	int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
	std::wstring w((size_t)n, L'\0');
	MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
	return w;
}
struct Handle {
	HINTERNET h;
	explicit Handle(HINTERNET x = nullptr) : h(x) {}
	~Handle() { if (h) WinHttpCloseHandle(h); }
	operator HINTERNET() const { return h; }
};
} // namespace

HttpResponse httpRequest(const HttpRequest &r) {
	HttpResponse out;
	std::wstring url = wide(r.url);
	URL_COMPONENTSW uc = {};
	uc.dwStructSize = sizeof uc;
	wchar_t host[256], path[2048];
	uc.lpszHostName = host; uc.dwHostNameLength = 256;
	uc.lpszUrlPath = path; uc.dwUrlPathLength = 2048;
	if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) { out.error = "bad URL"; return out; }
	// One session for the whole game: WinHTTP keeps its connections open and reuses them. A new session per request
	// meant a new TCP + TLS handshake every time, which over Wi-Fi sometimes took 2 s and held up the live moves.
	static HINTERNET session = WinHttpOpen(L"JonesNet/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
	if (!session) { out.error = "WinHTTP unavailable"; return out; }
	Handle conn(WinHttpConnect(session, std::wstring(host, uc.dwHostNameLength).c_str(), uc.nPort, 0));
	if (!conn) { out.error = "cannot connect"; return out; }
	bool secure = uc.nScheme == INTERNET_SCHEME_HTTPS;
	Handle req(WinHttpOpenRequest(conn, wide(r.method).c_str(), std::wstring(path, uc.dwUrlPathLength).c_str(), nullptr, WINHTTP_NO_REFERER,
	                              WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0));
	if (!req) { out.error = "cannot open request"; return out; }
	WinHttpSetTimeouts(req, r.timeoutMs, r.timeoutMs, r.timeoutMs, r.timeoutMs);   // per request (a long-poll waits longer)
	std::string hdr;
	for (auto &h : r.headers) hdr += h.first + ": " + h.second + "\r\n";
	std::wstring whdr = wide(hdr);
	if (!WinHttpSendRequest(req, whdr.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : whdr.c_str(), (DWORD)-1L,
	                        r.body.empty() ? WINHTTP_NO_REQUEST_DATA : (LPVOID)r.body.data(), (DWORD)r.body.size(), (DWORD)r.body.size(), 0)) {
		out.error = "send failed (error " + std::to_string(GetLastError()) + ")";
		return out;
	}
	if (!WinHttpReceiveResponse(req, nullptr)) { out.error = "no response (error " + std::to_string(GetLastError()) + ")"; return out; }
	DWORD status = 0, sz = sizeof status;
	WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
	out.status = (int)status;
	for (;;) {
		DWORD avail = 0;
		if (!WinHttpQueryDataAvailable(req, &avail) || avail == 0) break;
		std::string chunk(avail, '\0');
		DWORD got = 0;
		if (!WinHttpReadData(req, &chunk[0], avail, &got) || got == 0) break;
		out.body.append(chunk, 0, got);
		if (out.body.size() > (4u << 20)) break;
	}
	return out;
}

} // namespace jones

#else
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <sys/wait.h>
#include <unistd.h>

#include <dlfcn.h>
#include <mutex>

namespace jones {

// libcurl, loaded at run time so the game needs nothing extra to start: each thread keeps one handle, and with it one
// open connection to the server. Running the curl program meant a new TCP + TLS handshake for every request; over
// Wi-Fi that sometimes took 2 s, and the live moves queued up behind it. Without libcurl, the curl program is used.
namespace {
struct Curl {
	void *(*init)() = nullptr;
	int (*setopt)(void *, int, ...) = nullptr;
	int (*perform)(void *) = nullptr;
	int (*getinfo)(void *, int, ...) = nullptr;
	void (*reset)(void *) = nullptr;
	void (*cleanup)(void *) = nullptr;
	const char *(*strerror)(int) = nullptr;
	void *(*slistAppend)(void *, const char *) = nullptr;
	void (*slistFree)(void *) = nullptr;
	bool ok = false;
};
enum { kWriteData = 10001, kUrl = 10002, kWriteFn = 20011, kPostFields = 10015, kHeaders = 10023, kCustom = 10036,
       kPost = 47, kPostSize = 60, kHttpGet = 80, kNoSignal = 99, kTimeoutMs = 155, kConnectMs = 156, kKeepAlive = 213,
       kResponseCode = 0x200002 };

const Curl &curl() {
	static Curl c;
	static std::once_flag once;
	std::call_once(once, [] {
		if (getenv("JONES_HTTP_PROGRAM")) return;   // force the curl program (testing)
		void *h = nullptr;
		for (const char *n : {"libcurl.so.4", "libcurl-gnutls.so.4", "libcurl-nss.so.4", "libcurl.so"})
			if ((h = dlopen(n, RTLD_NOW | RTLD_LOCAL))) break;
		if (!h) return;
		auto sym = [&](const char *n) { return dlsym(h, n); };
		int (*globalInit)(long) = (int (*)(long))sym("curl_global_init");
		c.init = (void *(*)())sym("curl_easy_init");
		c.setopt = (int (*)(void *, int, ...))sym("curl_easy_setopt");
		c.perform = (int (*)(void *))sym("curl_easy_perform");
		c.getinfo = (int (*)(void *, int, ...))sym("curl_easy_getinfo");
		c.reset = (void (*)(void *))sym("curl_easy_reset");
		c.cleanup = (void (*)(void *))sym("curl_easy_cleanup");
		c.strerror = (const char *(*)(int))sym("curl_easy_strerror");
		c.slistAppend = (void *(*)(void *, const char *))sym("curl_slist_append");
		c.slistFree = (void (*)(void *))sym("curl_slist_free_all");
		c.ok = globalInit && c.init && c.setopt && c.perform && c.getinfo && c.reset && c.cleanup && c.strerror && c.slistAppend && c.slistFree
		       && globalInit(3) == 0;
	});
	return c;
}

size_t collect(char *p, size_t size, size_t n, void *ud) {
	std::string *s = (std::string *)ud;
	if (s->size() > (4u << 20)) return 0;
	s->append(p, size * n);
	return size * n;
}

bool viaLibcurl(const HttpRequest &r, HttpResponse &out) {
	const Curl &c = curl();
	if (!c.ok) return false;
	// The handle (its connection, and the pipes libcurl keeps with it) is closed when its thread ends: a turn upload
	// runs on a new thread each time, and a handle left behind per thread ran a long game out of file handles
	// (a limit of 1024 was reached after about 220 turns: name lookups then failed and the turn could not be sent).
	struct Handle { void *h = nullptr; ~Handle() { if (h) curl().cleanup(h); } };
	thread_local Handle th;
	void *&h = th.h;
	if (!h) h = c.init();
	if (!h) return false;
	c.reset(h);   // options back to defaults; the open connection and DNS cache stay
	void *hdrs = nullptr;
	for (auto &x : r.headers) hdrs = c.slistAppend(hdrs, (x.first + ": " + x.second).c_str());
	c.setopt(h, kUrl, r.url.c_str());
	c.setopt(h, kNoSignal, 1L);
	c.setopt(h, kKeepAlive, 1L);
	c.setopt(h, kTimeoutMs, (long)r.timeoutMs);
	c.setopt(h, kConnectMs, (long)std::min(r.timeoutMs, 8000));
	if (hdrs) c.setopt(h, kHeaders, hdrs);
	if (r.method == "GET") c.setopt(h, kHttpGet, 1L);
	else {
		c.setopt(h, kPost, 1L);
		c.setopt(h, kPostFields, r.body.c_str());
		c.setopt(h, kPostSize, (long)r.body.size());
		if (r.method != "POST") c.setopt(h, kCustom, r.method.c_str());
	}
	c.setopt(h, kWriteFn, &collect);
	c.setopt(h, kWriteData, &out.body);
	int rc = c.perform(h);
	if (hdrs) c.slistFree(hdrs);
	if (rc != 0) {
		out.status = 0; out.body.clear();
		out.error = std::string("cannot reach the server (") + c.strerror(rc) + ")";
		return true;
	}
	long code = 0;
	c.getinfo(h, kResponseCode, &code);
	out.status = (int)code;
	if (out.status == 0) out.error = "cannot reach the server";
	return true;
}
} // namespace

HttpResponse httpRequest(const HttpRequest &r) {
	HttpResponse out;
	if (viaLibcurl(r, out)) return out;
	int inPipe[2], outPipe[2];
	if (pipe(inPipe) || pipe(outPipe)) { out.error = "pipe failed"; return out; }
	std::vector<std::string> args{"curl", "-sS", "-m", std::to_string((r.timeoutMs + 999) / 1000), "-X", r.method};
	for (auto &h : r.headers) { args.push_back("-H"); args.push_back(h.first + ": " + h.second); }
	if (!r.body.empty()) { args.push_back("--data-binary"); args.push_back("@-"); }
	args.push_back("-w"); args.push_back("\n%{http_code}");
	args.push_back(r.url);
	pid_t pid = fork();
	if (pid < 0) { out.error = "fork failed"; return out; }
	if (pid == 0) {
		dup2(inPipe[0], 0); dup2(outPipe[1], 1);
		if (FILE *nul = fopen("/dev/null", "w")) dup2(fileno(nul), 2);
		close(inPipe[0]); close(inPipe[1]); close(outPipe[0]); close(outPipe[1]);
		std::vector<char *> argv;
		for (auto &a : args) argv.push_back(const_cast<char *>(a.c_str()));
		argv.push_back(nullptr);
		execvp("curl", argv.data());
		_exit(127);
	}
	close(inPipe[0]); close(outPipe[1]);
	size_t off = 0;
	while (off < r.body.size()) {
		ssize_t n = write(inPipe[1], r.body.data() + off, r.body.size() - off);
		if (n <= 0) break;
		off += (size_t)n;
	}
	close(inPipe[1]);
	char buf[4096];
	ssize_t n;
	std::string raw;
	while ((n = read(outPipe[0], buf, sizeof buf)) > 0) raw.append(buf, (size_t)n);
	close(outPipe[0]);
	int st = 0;
	waitpid(pid, &st, 0);
	size_t nl = raw.rfind('\n');
	if (nl == std::string::npos || WEXITSTATUS(st) != 0) { out.error = WEXITSTATUS(st) == 127 ? "curl is not installed" : "cannot reach the server"; return out; }
	out.status = atoi(raw.c_str() + nl + 1);
	out.body = raw.substr(0, nl);
	if (out.status == 0) out.error = "cannot reach the server";
	return out;
}

} // namespace jones
#endif
