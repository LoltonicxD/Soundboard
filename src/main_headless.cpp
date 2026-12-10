// Version sans fenêtre (Linux), uniquement pour les tests automatiques du moteur et de l'API.
#include <csignal>
#include <cstdio>
#include <cstdlib>

#include "api.hpp"

static std::atomic<bool> g_quit{false};
static void onSignal(int) { g_quit = true; }

int main(int argc, char** argv) {
    int port = 8765;
    fs::path data = fs::current_path();
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--port" && i + 1 < argc) port = std::atoi(argv[++i]);
        else if (a == "--data" && i + 1 < argc) data = argv[++i];
    }
    Engine eng(data);
    eng.init();
    HttpServer srv;
    std::string err;
    if (!srv.start(port, [&](const Request& rq) { return handleApi(eng, rq, port); }, err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    std::printf("Prêt : http://127.0.0.1:%d\n", port);
    while (!g_quit) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    srv.stop();
    eng.shutdown();
    return 0;
}
