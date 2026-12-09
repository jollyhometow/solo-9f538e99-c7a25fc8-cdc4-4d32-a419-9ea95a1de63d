// http_server.hpp — minimal single-process HTTP/1.1 server (POSIX sockets).
#ifndef MEMBRANE_HTTP_SERVER_HPP
#define MEMBRANE_HTTP_SERVER_HPP

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace membrane::http {

struct Response {
    int status = 200;
    std::string content_type = "application/json; charset=utf-8";
    std::string body;
    std::vector<std::pair<std::string, std::string>> extra_headers;
};

// Handler receives method, raw target (path?query) and request body.
using Handler =
    std::function<Response(const std::string& method,
                           const std::string& target,
                           const std::string& body)>;

// Bind all listed ports (IPv4 wildcard) and serve until SIGINT/SIGTERM.
// Returns 0 on clean shutdown, non-zero on bind/listen failure.
int runServer(const std::vector<uint16_t>& ports, Handler handler);

// One-shot HTTP GET used by container health checks: returns true iff the
// server answers with HTTP 200 and a body containing `"ok":true`.
bool healthCheck(const std::string& url, int timeoutSeconds = 3);

}  // namespace membrane::http

#endif  // MEMBRANE_HTTP_SERVER_HPP
