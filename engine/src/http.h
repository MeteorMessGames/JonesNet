// Blocking HTTPS client that keeps its connections open. Windows uses WinHTTP (built in); other systems use libcurl,
// loaded at run time, or the `curl` program if there is no libcurl.
#pragma once
#include <string>
#include <utility>
#include <vector>

namespace jones {

struct HttpRequest {
	std::string method = "GET", url, body;
	std::vector<std::pair<std::string, std::string>> headers;
	int timeoutMs = 8000;
};

struct HttpResponse {
	int status = 0;          // 0 = the request did not complete
	std::string body, error;
};

HttpResponse httpRequest(const HttpRequest &r);

} // namespace jones
