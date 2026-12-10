#pragma once
// API HTTP locale utilisée par le plugin D6 : état, lecture d'un son, arrêt.
#include <algorithm>

#include "engine.hpp"
#include "http.hpp"

inline Response jsonError(int st, const std::string& m) {
    Response r;
    r.status = st;
    r.body = "{\"error\":" + jstr(m) + "}";
    return r;
}
inline Response jsonOk(const std::string& extra = "") {
    Response r;
    r.body = "{\"ok\":true" + (extra.empty() ? "" : "," + extra) + "}";
    return r;
}

inline Response handleApi(Engine& eng, const Request& rq, int port) {
    const std::string p = std::to_string(port);
    const std::vector<std::string> okHosts = {"127.0.0.1:" + p, "localhost:" + p, "127.0.0.1", "localhost"};
    const std::vector<std::string> okOrigins = {"http://127.0.0.1:" + p, "http://localhost:" + p};
    auto in = [](const std::vector<std::string>& v, const std::string& s) { return std::find(v.begin(), v.end(), s) != v.end(); };

    // Protection : refuse les requêtes qui ne viennent pas de cette machine / de cette page
    auto h = rq.headers.find("host");
    if (h == rq.headers.end() || !in(okHosts, h->second)) return jsonError(403, "hote refuse");
    if (rq.method != "GET") {
        auto o = rq.headers.find("origin");
        if (o != rq.headers.end() && !in(okOrigins, o->second)) return jsonError(403, "origine refusee");
    }
    auto q = [&](const char* k) { auto it = rq.query.find(k); return it == rq.query.end() ? std::string() : it->second; };

    if (rq.method == "GET" && rq.path == "/api/state") {
        Response r;
        r.body = eng.stateJson();
        r.headers["Access-Control-Allow-Origin"] = "*";  // lecture seule, pour l'inspecteur du plugin
        return r;
    }
    if (rq.method != "POST") return jsonError(404, "introuvable");
    if (rq.path == "/api/play") {
        std::string res = eng.play(q("name"), q("mode"));
        if (res == "not_found") return jsonError(404, "son introuvable");
        return jsonOk("\"status\":" + jstr(res));
    }
    if (rq.path == "/api/stop") {
        if (!eng.stop(q("name"))) return jsonError(404, "son introuvable");
        return jsonOk();
    }
    return jsonError(404, "introuvable");
}
