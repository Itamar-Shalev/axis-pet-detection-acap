#include "http.hpp"
#include "events.hpp"
#include "runtime.hpp"

#include <fcgiapp.h>
#include <sys/stat.h>
#include <syslog.h>
#include <unistd.h>

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <stdexcept>
#include <string>

namespace {
std::string param(FCGX_Request& req, const char* name) {
    const char* v = FCGX_GetParam(name, req.envp);
    return v ? v : "";
}

std::string lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = c - 'A' + 'a';
    return s;
}

bool same_origin(FCGX_Request& req) {
    const auto site = param(req, "HTTP_SEC_FETCH_SITE");
    if (!site.empty() && site != "same-origin" && site != "none") return false;
    const auto origin = lower(param(req,"HTTP_ORIGIN"));
    if (origin.empty()) return true;
    const auto host = lower(param(req,"HTTP_HOST"));
    if (host.empty() || host.size() > 512) return false;
    const auto https = lower(param(req,"HTTPS"));
    const bool secure = https == "on" || https == "1" || param(req,"REQUEST_SCHEME") == "https" ||
                        param(req,"SERVER_PORT") == "443";
    return origin == (secure ? "https://" : "http://") + host;
}

int handle(FCGX_Request& req, Runtime& state) {
    const auto method = param(req, "REQUEST_METHOD");
    if (method != "GET" && method != "POST") return 405;
    if (!same_origin(req)) return 403;
    if (method == "GET") return 200;
    if (param(req,"HTTP_X_PET_REQUEST") != "1") return 403;
    auto type = lower(param(req, "CONTENT_TYPE"));
    if (type.substr(0, type.find(';')) != "application/json") return 415;
    const auto length = param(req, "CONTENT_LENGTH");
    unsigned size = 0;
    const char* end = length.data() + length.size();
    const auto parsed = std::from_chars(length.data(), end, size);
    if (parsed.ec != std::errc{} || parsed.ptr != end || !size) return 400;
    if (size > 1024) return 413;
    std::string body(size, '\0');
    if (FCGX_GetStr(body.data(), static_cast<int>(size), req.in) != static_cast<int>(size) ||
        body.find('\0') != std::string::npos) return 400;
    return state.update(body);
}

const char* reason(int status) {
    switch (status) {
        case 200: return "OK";
        case 400: return "Bad Request";
        case 403: return "Forbidden";
        case 405: return "Method Not Allowed";
        case 413: return "Payload Too Large";
        case 415: return "Unsupported Media Type";
        default: return "Internal Server Error";
    }
}
} // namespace

int open_api() {
    const char* path = std::getenv("FCGI_SOCKET_NAME");
    if (!path || *path != '/' || FCGX_Init() != 0)
        throw std::runtime_error("Missing ACAP FastCGI socket or initialization failed");
    int fd = FCGX_OpenSocket(path, 8);
    // AXIS OS httpd connects with a different uid. The manifest restricts
    // both the directory and this endpoint to camera administrators.
    if (fd < 0 || chmod(path, 0666) != 0) {
        if (fd >= 0) close(fd);
        throw std::runtime_error("Could not open ACAP FastCGI socket");
    }
    return fd;
}

void serve_api(int socket_fd, Runtime& runtime) {
    FCGX_Request req{};
    if (FCGX_InitRequest(&req, socket_fd, 0) != 0) {
        syslog(LOG_ERR,"Cannot initialize FastCGI request");
        runtime.stop = true;
        return;
    }
    while (!runtime.stop && FCGX_Accept_r(&req) >= 0) {
        int status = 500;
        std::string response;
        try {
            status = handle(req, runtime);
            if (status == 200) response = runtime.snapshot(events_ready());
        } catch (const std::exception&) {
            status = 500;
        }
        if (status != 200) response = std::string("{\"error\":\"") + reason(status) + "\"}";
        FCGX_FPrintF(req.out, "Status: %d %s\r\nContent-Type: application/json; charset=utf-8\r\n"
                            "Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n"
                            "Cross-Origin-Resource-Policy: same-origin\r\nContent-Length: %d\r\n\r\n",
                     status, reason(status), static_cast<int>(response.size()));
        FCGX_PutStr(response.data(), static_cast<int>(response.size()), req.out);
        FCGX_Finish_r(&req);
    }
    FCGX_Free(&req, 1);
    if (!runtime.stop) {
        syslog(LOG_ERR, "FastCGI listener exited unexpectedly");
        runtime.stop = true;
    }
}
