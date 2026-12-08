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
	Handle session(WinHttpOpen(L"JonesNet/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
	if (!session) { out.error = "WinHTTP unavailable"; return out; }
	WinHttpSetTimeouts(session, r.timeoutMs, r.timeoutMs, r.timeoutMs, r.timeoutMs);
	Handle conn(WinHttpConnect(session, std::wstring(host, uc.dwHostNameLength).c_str(), uc.nPort, 0));
	if (!conn) { out.error = "cannot connect"; return out; }
	bool secure = uc.nScheme == INTERNET_SCHEME_HTTPS;
	Handle req(WinHttpOpenRequest(conn, wide(r.method).c_str(), std::wstring(path, uc.dwUrlPathLength).c_str(), nullptr, WINHTTP_NO_REFERER,
	                              WINHTTP_DEFAULT_ACCEPT_TYPES, secure ? WINHTTP_FLAG_SECURE : 0));
	if (!req) { out.error = "cannot open request"; return out; }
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
#include <cstdio>
#include <cstdlib>
#include <sys/wait.h>
#include <unistd.h>

namespace jones {

HttpResponse httpRequest(const HttpRequest &r) {
	HttpResponse out;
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
