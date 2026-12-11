// Tiny blocking HTTP/1.1 client for plain http:// on the LAN (Winsock or BSD sockets).
#pragma once
#include <string>

struct HttpResponse {
    int status = 0;
    std::string body;
    std::string contentType;
    std::string error;  // transport error (connect/timeout); empty if a response arrived
    bool ok() const { return error.empty() && status >= 200 && status < 300; }
};

class HttpClient {
public:
    explicit HttpClient(const std::string& baseUrl);  // e.g. "http://simbox:8765"
    bool valid() const { return !host_.empty(); }
    const std::string& host() const { return host_; }
    int port() const { return port_; }

    HttpResponse request(const std::string& method, const std::string& path,
                         const std::string& body = "", const std::string& contentType = "application/json",
                         double timeoutSec = 30.0) const;
    HttpResponse get(const std::string& path, double timeoutSec = 30.0) const {
        return request("GET", path, "", "", timeoutSec);
    }

private:
    std::string host_;
    int port_ = 80;
    std::string prefix_;  // path prefix from the base URL, normally empty
};

std::string urlEncode(const std::string& s);
