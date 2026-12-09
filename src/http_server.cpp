// http_server.cpp — minimal HTTP/1.1 server with poll-based accept.
#include "http_server.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <iostream>
#include <string>

namespace membrane::http {

namespace {

const char* reasonPhrase(int status) {
    switch (status) {
        case 200: return "OK";
        case 204: return "No Content";
        case 400: return "Bad Request";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 413: return "Payload Too Large";
        case 500: return "Internal Server Error";
        default: return "OK";
    }
}

int makeListenSocket(uint16_t port) {
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    int one = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
#ifdef SO_REUSEPORT
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
#endif
    struct sockaddr_in addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);
    if (::bind(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0) {
        std::cerr << "bind 0.0.0.0:" << port << " failed: "
                  << std::strerror(errno) << "\n";
        ::close(fd);
        return -1;
    }
    if (::listen(fd, 64) != 0) {
        std::cerr << "listen :" << port << " failed: " << std::strerror(errno)
                  << "\n";
        ::close(fd);
        return -1;
    }
    return fd;
}

bool recvAll(int fd, std::string& buf, size_t need) {
    while (buf.size() < need) {
        char tmp[4096];
        ssize_t n = ::recv(fd, tmp, sizeof(tmp), 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        buf.append(tmp, static_cast<size_t>(n));
    }
    return true;
}

void sendAll(int fd, const std::string& data) {
    size_t sent = 0;
    while (sent < data.size()) {
        ssize_t n = ::send(fd, data.data() + sent, data.size() - sent,
                           MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return;
        }
        sent += static_cast<size_t>(n);
    }
}

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(
                              static_cast<unsigned char>(c)));
    return s;
}

// Handle one accepted connection.  Returns false if the connection could
// not be parsed; the caller still closes the fd.
void handleConnection(int cfd, Handler& handler) {
    struct timeval tv;
    tv.tv_sec = 15;
    tv.tv_usec = 0;
    ::setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(cfd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    int one = 1;
    ::setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

    std::string buf;
    buf.reserve(8192);
    bool headersDone = false;
    size_t headerEnd = 0;
    const size_t kMaxHeader = 64 * 1024;
    const size_t kMaxBody = 2 * 1024 * 1024;

    while (!headersDone) {
        char tmp[4096];
        ssize_t n = ::recv(cfd, tmp, sizeof(tmp), 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return;
        }
        if (n == 0) return;
        buf.append(tmp, static_cast<size_t>(n));
        headerEnd = buf.find("\r\n\r\n");
        if (headerEnd != std::string::npos) headersDone = true;
        if (buf.size() > kMaxHeader) return;
    }

    std::string headerBlock = buf.substr(0, headerEnd);
    std::string body = buf.substr(headerEnd + 4);

    // Parse request line.
    size_t eol = headerBlock.find("\r\n");
    std::string requestLine = headerBlock.substr(0, eol);
    std::string method, target, version;
    {
        size_t p1 = requestLine.find(' ');
        if (p1 == std::string::npos) return;
        size_t p2 = requestLine.find(' ', p1 + 1);
        if (p2 == std::string::npos) return;
        method = requestLine.substr(0, p1);
        target = requestLine.substr(p1 + 1, p2 - p1 - 1);
        version = requestLine.substr(p2 + 1);
    }

    long contentLength = 0;
    {
        size_t pos = 0;
        while (pos < headerBlock.size()) {
            size_t lineEnd = headerBlock.find("\r\n", pos);
            if (lineEnd == std::string::npos) lineEnd = headerBlock.size();
            std::string line = headerBlock.substr(pos, lineEnd - pos);
            size_t colon = line.find(':');
            if (colon != std::string::npos) {
                std::string name = lower(line.substr(0, colon));
                std::string value = line.substr(colon + 1);
                size_t a = value.find_first_not_of(" \t");
                if (a != std::string::npos) value = value.substr(a);
                if (name == "content-length") {
                    try {
                        contentLength = std::stol(value);
                    } catch (...) {
                        contentLength = -1;
                    }
                }
            }
            pos = lineEnd + 2;
        }
    }
    if (contentLength < 0 || contentLength > static_cast<long>(kMaxBody)) {
        Response r;
        r.status = 413;
        r.body = "{\"ok\":false,\"error\":{\"code\":\"PAYLOAD_TOO_LARGE\"}}";
        std::string out;
        out += "HTTP/1.1 413 Payload Too Large\r\n";
        out += "Content-Type: application/json\r\n";
        out += "Content-Length: " + std::to_string(r.body.size()) + "\r\n";
        out += "Connection: close\r\n\r\n";
        out += r.body;
        sendAll(cfd, out);
        return;
    }
    if (static_cast<long>(body.size()) < contentLength) {
        if (!recvAll(cfd, body, static_cast<size_t>(contentLength))) return;
    }
    body.resize(static_cast<size_t>(contentLength));

    Response resp;
    try {
        if (method == "OPTIONS") {
            resp.status = 204;
            resp.body.clear();
        } else {
            resp = handler(method, target, body);
        }
    } catch (...) {
        resp.status = 500;
        resp.content_type = "application/json; charset=utf-8";
        resp.body = "{\"ok\":false,\"error\":{\"code\":\"INTERNAL\",\"message\":\"handler threw\"}}";
    }

    std::string out;
    out += "HTTP/1.1 " + std::to_string(resp.status) + " " +
           reasonPhrase(resp.status) + "\r\n";
    out += "Content-Type: " + resp.content_type + "\r\n";
    out += "Content-Length: " + std::to_string(resp.body.size()) + "\r\n";
    out += "Connection: close\r\n";
    out += "Access-Control-Allow-Origin: *\r\n";
    out += "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n";
    out += "Access-Control-Allow-Headers: Content-Type\r\n";
    for (const auto& h : resp.extra_headers)
        out += h.first + ": " + h.second + "\r\n";
    out += "\r\n";
    out += resp.body;
    sendAll(cfd, out);
}

}  // namespace

int runServer(const std::vector<uint16_t>& ports, Handler handler) {
    std::vector<int> lfds;
    for (uint16_t port : ports) {
        int fd = makeListenSocket(port);
        if (fd < 0) {
            // One unavailable port (e.g. already in use) must not kill the
            // whole service as long as another port binds.
            continue;
        }
        lfds.push_back(fd);
        std::cout << "membrane-contact-service listening on 0.0.0.0:" << port
                  << std::endl;
    }
    if (lfds.empty()) {
        std::cerr << "no listen port available\n";
        return 1;
    }

    std::vector<struct pollfd> pfds(lfds.size());
    for (size_t i = 0; i < lfds.size(); ++i) {
        pfds[i].fd = lfds[i];
        pfds[i].events = POLLIN;
        pfds[i].revents = 0;
    }

    for (;;) {
        int pr = ::poll(pfds.data(), static_cast<nfds_t>(pfds.size()), -1);
        if (pr < 0) {
            if (errno == EINTR) continue;
            std::cerr << "poll failed: " << std::strerror(errno) << "\n";
            break;
        }
        for (size_t i = 0; i < pfds.size(); ++i) {
            if ((pfds[i].revents & POLLIN) == 0) continue;
            struct sockaddr_in ca;
            socklen_t clen = sizeof(ca);
            int cfd = ::accept(lfds[i],
                               reinterpret_cast<struct sockaddr*>(&ca), &clen);
            if (cfd < 0) {
                if (errno == EINTR) continue;
                continue;
            }
            handleConnection(cfd, handler);
            ::close(cfd);
        }
    }
    for (int f : lfds) ::close(f);
    return 1;
}

bool healthCheck(const std::string& url, int timeoutSeconds) {
    // Very small URL parser: http://host:port/path
    std::string u = url;
    const std::string prefix = "http://";
    if (u.rfind(prefix, 0) != 0) return false;
    u = u.substr(prefix.size());
    std::string hostport = u.substr(0, u.find('/'));
    std::string path = u.find('/') == std::string::npos
                           ? "/"
                           : u.substr(u.find('/'));
    std::string host = hostport.substr(0, hostport.find(':'));
    uint16_t port = 80;
    size_t colon = hostport.find(':');
    if (colon != std::string::npos)
        port = static_cast<uint16_t>(std::stoi(hostport.substr(colon + 1)));

    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return false;
    struct timeval tv;
    tv.tv_sec = timeoutSeconds;
    tv.tv_usec = 0;
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_in addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (::inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1) {
        ::close(fd);
        return false;
    }
    if (::connect(fd, reinterpret_cast<struct sockaddr*>(&addr),
                  sizeof(addr)) != 0) {
        ::close(fd);
        return false;
    }
    std::string req = "GET " + path + " HTTP/1.1\r\nHost: " + hostport +
                      "\r\nConnection: close\r\n\r\n";
    if (::send(fd, req.data(), req.size(), MSG_NOSIGNAL) < 0) {
        ::close(fd);
        return false;
    }
    std::string resp;
    char tmp[4096];
    for (;;) {
        ssize_t n = ::recv(fd, tmp, sizeof(tmp), 0);
        if (n <= 0) break;
        resp.append(tmp, static_cast<size_t>(n));
        if (resp.size() > 64 * 1024) break;
    }
    ::close(fd);
    return resp.find("200 OK") != std::string::npos &&
           resp.find("\"ok\":true") != std::string::npos;
}

}  // namespace membrane::http
