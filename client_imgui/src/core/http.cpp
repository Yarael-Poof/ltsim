#include "http.h"

#include <cctype>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using sock_t = SOCKET;
static const sock_t kBadSock = INVALID_SOCKET;
static void closeSock(sock_t s) { closesocket(s); }
static int lastErr() { return WSAGetLastError(); }
static bool wouldBlock(int e) { return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS; }
struct WsaInit {
    WsaInit() { WSADATA d; WSAStartup(MAKEWORD(2, 2), &d); }
    ~WsaInit() { WSACleanup(); }
};
static WsaInit g_wsa;
static const int kSendFlags = 0;
static void setNonBlocking(sock_t s, bool nb) { u_long m = nb ? 1 : 0; ioctlsocket(s, FIONBIO, &m); }
#else
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
using sock_t = int;
static const sock_t kBadSock = -1;
static void closeSock(sock_t s) { ::close(s); }
static int lastErr() { return errno; }
static bool wouldBlock(int e) { return e == EINPROGRESS || e == EWOULDBLOCK || e == EAGAIN; }
static const int kSendFlags = MSG_NOSIGNAL;
static void setNonBlocking(sock_t s, bool nb) {
    int f = fcntl(s, F_GETFL, 0);
    fcntl(s, F_SETFL, nb ? (f | O_NONBLOCK) : (f & ~O_NONBLOCK));
}
#endif

namespace {

struct Sock {
    sock_t s = kBadSock;
    ~Sock() { if (s != kBadSock) closeSock(s); }
};

// wait until readable/writable; returns false on timeout
bool waitFor(sock_t s, bool write, double sec) {
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(s, &fds);
    timeval tv;
    tv.tv_sec = long(sec);
    tv.tv_usec = long((sec - double(tv.tv_sec)) * 1e6);
    int r = select(int(s + 1), write ? nullptr : &fds, write ? &fds : nullptr, nullptr, &tv);
    return r > 0;
}

std::string lower(std::string s) {
    for (auto& c : s) c = char(std::tolower((unsigned char)c));
    return s;
}

bool decodeChunked(const std::string& in, std::string& out) {
    size_t p = 0;
    out.clear();
    while (true) {
        size_t eol = in.find("\r\n", p);
        if (eol == std::string::npos) return false;
        size_t n = std::strtoul(in.substr(p, eol - p).c_str(), nullptr, 16);
        p = eol + 2;
        if (n == 0) return true;
        if (p + n > in.size()) return false;
        out.append(in, p, n);
        p += n + 2;
    }
}

}  // namespace

HttpClient::HttpClient(const std::string& baseUrl) {
    std::string u = baseUrl;
    while (!u.empty() && std::isspace((unsigned char)u.back())) u.pop_back();
    while (!u.empty() && std::isspace((unsigned char)u.front())) u.erase(u.begin());
    if (u.rfind("http://", 0) == 0) u = u.substr(7);
    else if (u.find("://") != std::string::npos) return;  // https etc. not supported
    size_t slash = u.find('/');
    if (slash != std::string::npos) {
        prefix_ = u.substr(slash);
        while (!prefix_.empty() && prefix_.back() == '/') prefix_.pop_back();
        u = u.substr(0, slash);
    }
    size_t colon = u.rfind(':');
    if (colon != std::string::npos && u.find(']') == std::string::npos) {
        port_ = std::atoi(u.c_str() + colon + 1);
        u = u.substr(0, colon);
    }
    if (port_ <= 0 || port_ > 65535) return;
    host_ = u;
}

HttpResponse HttpClient::request(const std::string& method, const std::string& path, const std::string& body,
                                 const std::string& contentType, double timeoutSec) const {
    HttpResponse r;
    if (!valid()) { r.error = "invalid server URL (expected http://host:port)"; return r; }

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    if (getaddrinfo(host_.c_str(), std::to_string(port_).c_str(), &hints, &res) != 0 || !res) {
        r.error = "cannot resolve host " + host_;
        return r;
    }
    Sock sk;
    std::string lastError = "connect failed";
    for (addrinfo* ai = res; ai; ai = ai->ai_next) {
        sock_t s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s == kBadSock) continue;
        setNonBlocking(s, true);
        int rc = connect(s, ai->ai_addr, int(ai->ai_addrlen));
        bool ok = rc == 0;
        if (!ok && wouldBlock(lastErr()) && waitFor(s, true, 3.0)) {
            int err = 0;
            socklen_t len = sizeof err;
            getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&err), &len);
            ok = err == 0;
            if (!ok) lastError = "connection refused";
        } else if (!ok) {
            lastError = "cannot connect (timeout)";
        }
        if (ok) { setNonBlocking(s, false); sk.s = s; break; }
        closeSock(s);
    }
    freeaddrinfo(res);
    if (sk.s == kBadSock) { r.error = lastError + " to " + host_ + ":" + std::to_string(port_); return r; }
    int one = 1;
    setsockopt(sk.s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&one), sizeof one);

    std::string req = method + " " + prefix_ + path + " HTTP/1.1\r\nHost: " + host_ + ":" + std::to_string(port_) +
                      "\r\nConnection: close\r\nAccept-Encoding: identity\r\n";
    if (!body.empty() || method == "POST") {
        req += "Content-Type: " + (contentType.empty() ? std::string("application/octet-stream") : contentType) + "\r\n";
        req += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    }
    req += "\r\n";

    auto sendAll = [&](const char* d, size_t n) {
        while (n) {
            if (!waitFor(sk.s, true, timeoutSec)) return false;
            int k = send(sk.s, d, int(n > (1 << 20) ? (1 << 20) : n), kSendFlags);
            if (k <= 0) return false;
            d += k;
            n -= size_t(k);
        }
        return true;
    };
    if (!sendAll(req.data(), req.size()) || !sendAll(body.data(), body.size())) {
        r.error = "send failed";
        return r;
    }

    std::string raw;
    char buf[64 * 1024];
    size_t headerEnd = std::string::npos;
    long long contentLength = -1;
    while (true) {
        if (!waitFor(sk.s, false, timeoutSec)) { r.error = "timeout waiting for server"; return r; }
        int k = recv(sk.s, buf, sizeof buf, 0);
        if (k < 0) { r.error = "receive failed"; return r; }
        if (k == 0) break;
        raw.append(buf, size_t(k));
        if (headerEnd == std::string::npos) {
            headerEnd = raw.find("\r\n\r\n");
            if (headerEnd != std::string::npos) {
                std::string h = lower(raw.substr(0, headerEnd));
                size_t cl = h.find("\r\ncontent-length:");
                if (cl != std::string::npos) contentLength = std::atoll(h.c_str() + cl + 17);
            }
        }
        if (headerEnd != std::string::npos && contentLength >= 0 &&
            raw.size() >= headerEnd + 4 + size_t(contentLength))
            break;
    }
    if (headerEnd == std::string::npos) { r.error = "malformed HTTP response"; return r; }

    std::string head = raw.substr(0, headerEnd);
    size_t sp = head.find(' ');
    r.status = sp == std::string::npos ? 0 : std::atoi(head.c_str() + sp + 1);
    std::string lh = lower(head);
    size_t ct = lh.find("\r\ncontent-type:");
    if (ct != std::string::npos) {
        size_t e = lh.find("\r\n", ct + 2);
        r.contentType = head.substr(ct + 15, e == std::string::npos ? std::string::npos : e - ct - 15);
        while (!r.contentType.empty() && r.contentType.front() == ' ') r.contentType.erase(r.contentType.begin());
    }
    std::string payload = raw.substr(headerEnd + 4);
    if (lh.find("transfer-encoding: chunked") != std::string::npos) {
        if (!decodeChunked(payload, r.body)) r.error = "bad chunked encoding";
    } else {
        if (contentLength >= 0 && payload.size() > size_t(contentLength)) payload.resize(size_t(contentLength));
        r.body = std::move(payload);
    }
    return r;
}

std::string urlEncode(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out += char(c);
        else { out += '%'; out += hex[c >> 4]; out += hex[c & 15]; }
    }
    return out;
}
