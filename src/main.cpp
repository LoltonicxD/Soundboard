// Soundboard Multitonic : joue des sons vers un périphérique audio (ex. un câble virtuel qui sert de micro).
// Interface : page web locale (http://127.0.0.1:8765). Contrôle : API HTTP locale (utilisée par le plugin D6).
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <iostream>

#include "http.hpp"  // doit venir avant <windows.h> (winsock2)
#include "engine.hpp"

#ifdef _WIN32
  #include <windows.h>
#endif

static std::atomic<bool> g_quit{false};
static void onSignal(int) { g_quit = true; }

static fs::path exeDir() {
#ifdef _WIN32
    char b[MAX_PATH];
    DWORD n = GetModuleFileNameA(nullptr, b, MAX_PATH);
    return fs::path(std::string(b, n)).parent_path();
#else
    std::error_code ec;
    fs::path p = fs::read_symlink("/proc/self/exe", ec);
    return ec ? fs::current_path() : p.parent_path();
#endif
}

static bool readText(const fs::path& p, std::string& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return true;
}

static Response jerr(int st, const std::string& m) {
    Response r;
    r.status = st;
    r.body = "{\"error\":" + jstr(m) + "}";
    return r;
}
static Response jok(const std::string& extra = "") {
    Response r;
    r.body = "{\"ok\":true" + (extra.empty() ? "" : "," + extra) + "}";
    return r;
}

int main(int argc, char** argv) {
    int port = 8765;
    fs::path data = exeDir();
    bool openBrowser = true;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--port" && i + 1 < argc) port = std::atoi(argv[++i]);
        else if (a == "--data" && i + 1 < argc) data = argv[++i];
        else if (a == "--no-browser") openBrowser = false;
    }
    fs::path webDir;
    for (fs::path c : {exeDir() / "web", exeDir().parent_path() / "web", fs::current_path() / "web"})
        if (fs::exists(c / "index.html")) { webDir = c; break; }
    if (webDir.empty()) { std::fprintf(stderr, "Dossier web/ introuvable à côté du programme.\n"); return 1; }

    Engine eng(data);
    eng.init();

    const std::string p = std::to_string(port);
    const std::vector<std::string> okHosts = {"127.0.0.1:" + p, "localhost:" + p, "127.0.0.1", "localhost"};
    const std::vector<std::string> okOrigins = {"http://127.0.0.1:" + p, "http://localhost:" + p};
    auto in = [](const std::vector<std::string>& v, const std::string& s) { return std::find(v.begin(), v.end(), s) != v.end(); };

    HttpServer srv;
    std::string err;
    bool started = srv.start(port, [&](const Request& rq) -> Response {
        // Protection : refuse les requêtes qui ne viennent pas de cette machine / de cette page
        auto h = rq.headers.find("host");
        if (h == rq.headers.end() || !in(okHosts, h->second)) return jerr(403, "hote refuse");
        if (rq.method != "GET") {
            auto o = rq.headers.find("origin");
            if (o != rq.headers.end() && !in(okOrigins, o->second)) return jerr(403, "origine refusee");
        }
        auto q = [&](const char* k) { auto it = rq.query.find(k); return it == rq.query.end() ? std::string() : it->second; };

        if (rq.method == "GET") {
            if (rq.path == "/api/state") {
                Response r;
                r.body = eng.stateJson();
                r.headers["Access-Control-Allow-Origin"] = "*";  // lecture seule, pour l'inspecteur du plugin
                return r;
            }
            std::string f = rq.path == "/" ? "index.html" : rq.path.substr(1);
            bool safe = !f.empty();
            for (char c : f) if (!(std::isalnum((unsigned char)c) || c == '.' || c == '_' || c == '-')) safe = false;
            std::string txt;
            if (!safe || f.find("..") != std::string::npos || !readText(webDir / f, txt)) return jerr(404, "introuvable");
            Response r;
            r.body = txt;
            r.type = f.size() > 3 && f.substr(f.size() - 3) == ".js" ? "application/javascript; charset=utf-8"
                   : f.size() > 4 && f.substr(f.size() - 4) == ".css" ? "text/css; charset=utf-8"
                   : "text/html; charset=utf-8";
            return r;
        }
        if (rq.method != "POST") return jerr(404, "introuvable");

        if (rq.path == "/api/play") {
            std::string mode = q("mode");
            std::string res = eng.play(q("name"), mode);
            if (res == "not_found") return jerr(404, "son introuvable");
            return jok("\"status\":" + jstr(res));
        }
        if (rq.path == "/api/stop") {
            if (!eng.stop(q("name"))) return jerr(404, "son introuvable");
            return jok();
        }
        if (rq.path == "/api/upload") {
            std::string e;
            if (!eng.addSound(q("name"), rq.body, e)) return jerr(400, e);
            return jok();
        }
        if (rq.path == "/api/delete") {
            if (!eng.removeSound(q("name"))) return jerr(404, "son introuvable");
            return jok();
        }
        if (rq.path == "/api/volume") {
            float v = 1.f;
            try { v = std::stof(q("v")); } catch (...) { return jerr(400, "volume invalide"); }
            if (!eng.setSoundVolume(q("name"), v)) return jerr(404, "son introuvable");
            return jok();
        }
        if (rq.path == "/api/config") {
            eng.configure(rq.query);
            return jok();
        }
        return jerr(404, "introuvable");
    }, err);
    if (!started) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }

    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    std::printf("Soundboard prêt : http://127.0.0.1:%d  (Ctrl+C pour quitter)\n", port);
    std::printf("Dossier des sons : %s\n", (data / "sounds").string().c_str());
#ifdef _WIN32
    if (openBrowser) std::system(("start \"\" http://127.0.0.1:" + p).c_str());
#else
    (void)openBrowser;
#endif
    while (!g_quit) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    srv.stop();
    eng.shutdown();
    return 0;
}
