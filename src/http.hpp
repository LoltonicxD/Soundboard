#pragma once
// Mini serveur HTTP local (127.0.0.1 uniquement), sans dépendance.
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
  #include <winsock2.h>
  #include <ws2tcpip.h>
  using sock_t = SOCKET;
  inline void closeSock(sock_t s) { closesocket(s); }
  constexpr sock_t kBadSock = INVALID_SOCKET;
  #define SB_SEND_FLAGS 0
#else
  #include <arpa/inet.h>
  #include <netinet/in.h>
  #include <sys/socket.h>
  #include <sys/time.h>
  #include <unistd.h>
  using sock_t = int;
  inline void closeSock(sock_t s) { ::close(s); }
  constexpr sock_t kBadSock = -1;
  #define SB_SEND_FLAGS MSG_NOSIGNAL
#endif

struct Request {
    std::string method, path;
    std::map<std::string, std::string> query, headers;
    std::vector<uint8_t> body;
};
struct Response {
    int status = 200;
    std::string type = "application/json; charset=utf-8";
    std::string body;
    std::map<std::string, std::string> headers;
};

inline std::string urlDecode(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '+') o += ' ';
        else if (s[i] == '%' && i + 2 < s.size() && std::isxdigit((unsigned char)s[i + 1]) && std::isxdigit((unsigned char)s[i + 2])) {
            o += (char)std::strtol(s.substr(i + 1, 2).c_str(), nullptr, 16);
            i += 2;
        } else o += s[i];
    }
    return o;
}

class HttpServer {
public:
    using Handler = std::function<Response(const Request&)>;
    static constexpr size_t kMaxBody = 120u * 1024u * 1024u;

    bool start(int port, Handler h, std::string& err) {
#ifdef _WIN32
        WSADATA w;
        WSAStartup(MAKEWORD(2, 2), &w);
#endif
        handler_ = std::move(h);
        ls_ = socket(AF_INET, SOCK_STREAM, 0);
        if (ls_ == kBadSock) { err = "socket() a échoué"; return false; }
#ifndef _WIN32
        int one = 1;
        setsockopt(ls_, SOL_SOCKET, SO_REUSEADDR, (const char*)&one, sizeof one);
#endif
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons((uint16_t)port);
        inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
        if (bind(ls_, (sockaddr*)&a, sizeof a) != 0 || listen(ls_, 16) != 0) {
            err = "Port " + std::to_string(port) + " indisponible (déjà utilisé ?)";
            closeSock(ls_);
            return false;
        }
        run_ = true;
        th_ = std::thread([this] { acceptLoop(); });
        return true;
    }
    void stop() {
        run_ = false;
        if (th_.joinable()) th_.join();
        for (int i = 0; i < 50 && active_ > 0; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(50));
        if (ls_ != kBadSock) { closeSock(ls_); ls_ = kBadSock; }
    }

private:
    sock_t ls_ = kBadSock;
    std::thread th_;
    std::atomic<bool> run_{false};
    std::atomic<int> active_{0};
    Handler handler_;

    void acceptLoop() {
        while (run_) {
            fd_set fs;
            FD_ZERO(&fs);
            FD_SET(ls_, &fs);
            timeval tv{0, 200000};
            int r = select((int)ls_ + 1, &fs, nullptr, nullptr, &tv);
            if (r <= 0) continue;
            sock_t c = accept(ls_, nullptr, nullptr);
            if (c == kBadSock) continue;
            ++active_;
            std::thread([this, c] { serve(c); --active_; }).detach();
        }
    }

    static void sendAll(sock_t c, const char* p, size_t n) {
        while (n > 0) {
            int k = (int)send(c, p, (int)std::min<size_t>(n, 1 << 20), SB_SEND_FLAGS);
            if (k <= 0) return;
            p += k;
            n -= (size_t)k;
        }
    }
    static const char* statusText(int s) {
        switch (s) {
            case 200: return "OK";
            case 400: return "Bad Request";
            case 403: return "Forbidden";
            case 404: return "Not Found";
            case 413: return "Payload Too Large";
            case 431: return "Request Header Fields Too Large";
            default: return "Internal Server Error";
        }
    }
    static void reply(sock_t c, const Response& r) {
        std::string h = "HTTP/1.1 " + std::to_string(r.status) + " " + statusText(r.status) + "\r\nContent-Type: " + r.type +
                        "\r\nContent-Length: " + std::to_string(r.body.size()) + "\r\nConnection: close\r\nCache-Control: no-store\r\n";
        for (auto& kv : r.headers) h += kv.first + ": " + kv.second + "\r\n";
        h += "\r\n";
        sendAll(c, h.data(), h.size());
        sendAll(c, r.body.data(), r.body.size());
    }
    static Response err(int st, const std::string& m) {
        Response r;
        r.status = st;
        r.body = "{\"error\":\"" + m + "\"}";
        return r;
    }

    void serve(sock_t c) {
#ifdef _WIN32
        DWORD to = 15000;
        setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (const char*)&to, sizeof to);
#else
        timeval to{15, 0};
        setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (const char*)&to, sizeof to);
#endif
        std::string acc;
        std::vector<char> buf(65536);
        size_t hend;
        while ((hend = acc.find("\r\n\r\n")) == std::string::npos) {
            int n = (int)recv(c, buf.data(), (int)buf.size(), 0);
            if (n <= 0) { closeSock(c); return; }
            acc.append(buf.data(), (size_t)n);
            if (acc.size() > 32768 && acc.find("\r\n\r\n") == std::string::npos) {
                reply(c, err(431, "en-tetes trop longs"));
                closeSock(c);
                return;
            }
        }
        Request req;
        std::string head = acc.substr(0, hend);
        size_t le = head.find("\r\n");
        std::string line = head.substr(0, le);
        size_t s1 = line.find(' '), s2 = line.find(' ', s1 + 1);
        if (s1 == std::string::npos || s2 == std::string::npos) { reply(c, err(400, "requete invalide")); closeSock(c); return; }
        req.method = line.substr(0, s1);
        std::string target = line.substr(s1 + 1, s2 - s1 - 1);
        size_t q = target.find('?');
        req.path = urlDecode(target.substr(0, q));
        if (q != std::string::npos) {
            std::string qs = target.substr(q + 1);
            size_t p = 0;
            while (p <= qs.size()) {
                size_t e = qs.find('&', p);
                if (e == std::string::npos) e = qs.size();
                std::string kv = qs.substr(p, e - p);
                if (!kv.empty()) {
                    size_t eq = kv.find('=');
                    if (eq == std::string::npos) req.query[urlDecode(kv)] = "";
                    else req.query[urlDecode(kv.substr(0, eq))] = urlDecode(kv.substr(eq + 1));
                }
                p = e + 1;
            }
        }
        size_t pos = le == std::string::npos ? head.size() : le + 2;
        while (pos < head.size()) {
            size_t e = head.find("\r\n", pos);
            if (e == std::string::npos) e = head.size();
            std::string l = head.substr(pos, e - pos);
            size_t col = l.find(':');
            if (col != std::string::npos) {
                std::string k = l.substr(0, col), v = l.substr(col + 1);
                for (auto& ch : k) ch = (char)std::tolower((unsigned char)ch);
                v.erase(0, v.find_first_not_of(" \t"));
                while (!v.empty() && (v.back() == ' ' || v.back() == '\t')) v.pop_back();
                req.headers[k] = v;
            }
            pos = e + 2;
        }
        size_t clen = 0;
        if (req.headers.count("content-length")) clen = (size_t)std::strtoull(req.headers["content-length"].c_str(), nullptr, 10);
        if (clen > kMaxBody) { reply(c, err(413, "fichier trop gros")); closeSock(c); return; }
        req.body.assign(acc.begin() + (long)hend + 4, acc.end());
        while (req.body.size() < clen) {
            int n = (int)recv(c, buf.data(), (int)buf.size(), 0);
            if (n <= 0) { closeSock(c); return; }
            req.body.insert(req.body.end(), buf.data(), buf.data() + n);
        }
        if (req.body.size() > clen) req.body.resize(clen);
        Response r;
        try { r = handler_(req); } catch (...) { r = err(500, "erreur interne"); }
        reply(c, r);
        closeSock(c);
    }
};
