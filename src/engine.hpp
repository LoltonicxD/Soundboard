#pragma once
// Bibliothèque de sons, mixeur et sorties audio.
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "audio.hpp"
#include "wav.hpp"

namespace fs = std::filesystem;

struct Sound {
    std::string name;
    std::vector<int16_t> pcm;  // stéréo entrelacé, 48 kHz
    std::atomic<float> gain{1.f};
    double seconds() const { return pcm.size() / 2.0 / kRate; }
};

class Mixer {
    struct Voice { std::shared_ptr<Sound> s; size_t pos = 0; };
    std::mutex m_;
    std::vector<Voice> v_;
    std::vector<float> acc_;

public:
    std::atomic<float> master{1.f};

    void play(const std::shared_ptr<Sound>& s) {
        std::lock_guard<std::mutex> l(m_);
        if (v_.size() < 64) v_.push_back({s, 0});
    }
    void stopSound(const Sound* s) {
        std::lock_guard<std::mutex> l(m_);
        for (size_t i = v_.size(); i-- > 0;) if (v_[i].s.get() == s) v_.erase(v_.begin() + i);
    }
    void stopAll() {
        std::lock_guard<std::mutex> l(m_);
        v_.clear();
    }
    bool isPlaying(const Sound* s) {
        std::lock_guard<std::mutex> l(m_);
        for (auto& v : v_) if (v.s.get() == s) return true;
        return false;
    }
    void render(int16_t* out, size_t frames) {
        std::lock_guard<std::mutex> l(m_);
        acc_.assign(frames * 2, 0.f);
        for (size_t i = v_.size(); i-- > 0;) {
            Voice& v = v_[i];
            const size_t total = v.s->pcm.size();
            const size_t n = std::min(frames * 2, total - v.pos);
            const float g = v.s->gain.load() / 32768.f;
            const int16_t* p = v.s->pcm.data() + v.pos;
            for (size_t k = 0; k < n; ++k) acc_[k] += p[k] * g;
            v.pos += n;
            if (v.pos >= total) v_.erase(v_.begin() + i);
        }
        const float mv = master.load();
        for (size_t k = 0; k < frames * 2; ++k) {
            float x = acc_[k] * mv;
            x = std::max(-1.f, std::min(1.f, x));
            out[k] = (int16_t)std::lrintf(x * 32767.f);
        }
    }
};

class Output {
    std::string tag_;
    std::unique_ptr<AudioBackend> be_;
    std::thread th_;
    std::atomic<bool> run_{false};
    std::mutex em_;
    std::string error_;

    void loop() {
        std::vector<int16_t> buf(kChunk * 2);
        while (run_) {
            mixer.render(buf.data(), kChunk);
            be_->write(buf.data(), kChunk);
        }
    }

public:
    Mixer mixer;
    explicit Output(std::string tag) : tag_(std::move(tag)) {}
    ~Output() { stop(); }

    bool running() const { return run_; }
    std::string error() { std::lock_guard<std::mutex> l(em_); return error_; }

    bool start(const std::string& match) {
        stop();
        auto be = makeAudioBackend(tag_);
        std::string e;
        if (!be->open(match, e)) {
            std::lock_guard<std::mutex> l(em_);
            error_ = e;
            return false;
        }
        { std::lock_guard<std::mutex> l(em_); error_.clear(); }
        be_ = std::move(be);
        run_ = true;
        th_ = std::thread([this] { loop(); });
        return true;
    }
    void stop() {
        run_ = false;
        if (th_.joinable()) th_.join();
        if (be_) { be_->close(); be_.reset(); }
        mixer.stopAll();
    }
};

inline std::string jstr(const std::string& s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            default:
                if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
                else o += (char)c;
        }
    }
    return o + "\"";
}

inline std::string sanitizeName(const std::string& in) {
    std::string o;
    for (unsigned char c : in) {
        bool ok = std::isalnum(c) || c >= 0x80 || c == ' ' || c == '_' || c == '-' || c == '(' || c == ')' || c == '.';
        o += ok ? (char)c : '_';
    }
    // pas de point/espace en tête ou fin, pas de ".." résiduel
    while (!o.empty() && (o.front() == '.' || o.front() == ' ')) o.erase(o.begin());
    while (!o.empty() && (o.back() == '.' || o.back() == ' ')) o.pop_back();
    size_t p;
    while ((p = o.find("..")) != std::string::npos) o.replace(p, 2, "_");
    if (o.size() > 80) o.resize(80);
    return o;
}

class Engine {
    fs::path base_, dir_;
    std::mutex m_;
    std::map<std::string, std::shared_ptr<Sound>> sounds_;
    std::map<std::string, float> gains_;
    Output out_{"output"}, mon_{"monitor"};
    std::string outDev_, monDev_;
    float outVol_ = 1.f, monVol_ = 1.f;

    static float clampf(float v, float lo, float hi) { return std::max(lo, std::min(hi, v)); }

    void saveConfigLocked() {
        std::ofstream f(base_ / "soundboard.cfg", std::ios::trunc);
        f << "output=" << outDev_ << "\nmonitor=" << monDev_ << "\nvolume=" << outVol_ << "\nmonvolume=" << monVol_ << "\n";
        for (auto& g : gains_) f << "sv." << g.first << "=" << g.second << "\n";
    }
    void loadConfig() {
        std::ifstream f(base_ / "soundboard.cfg");
        std::string line;
        while (std::getline(f, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            size_t e = line.find('=');
            if (e == std::string::npos) continue;
            std::string k = line.substr(0, e), v = line.substr(e + 1);
            try {
                if (k == "output") outDev_ = v;
                else if (k == "monitor") monDev_ = v;
                else if (k == "volume") outVol_ = clampf(std::stof(v), 0.f, 2.f);
                else if (k == "monvolume") monVol_ = clampf(std::stof(v), 0.f, 2.f);
                else if (k.rfind("sv.", 0) == 0) gains_[k.substr(3)] = clampf(std::stof(v), 0.f, 2.f);
            } catch (...) {}
        }
    }
    void applyOutputsLocked() {
        out_.mixer.master = outVol_;
        mon_.mixer.master = monVol_;
        out_.start(outDev_);
        if (monDev_.empty()) mon_.stop(); else mon_.start(monDev_);
    }
    std::shared_ptr<Sound> makeSound(const std::string& name, std::vector<int16_t>&& pcm) {
        auto s = std::make_shared<Sound>();
        s->name = name;
        s->pcm = std::move(pcm);
        auto g = gains_.find(name);
        s->gain = g != gains_.end() ? g->second : 1.f;
        return s;
    }
    static bool readFile(const fs::path& p, std::vector<uint8_t>& b) {
        std::ifstream f(p, std::ios::binary);
        if (!f) return false;
        b.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
        return true;
    }

public:
    explicit Engine(fs::path base) : base_(std::move(base)), dir_(base_ / "sounds") {}

    void init() {
        std::lock_guard<std::mutex> l(m_);
        fs::create_directories(dir_);
        loadConfig();
        for (auto& e : fs::directory_iterator(dir_)) {
            if (!e.is_regular_file()) continue;
            std::string ext = e.path().extension().string();
            for (auto& c : ext) c = (char)std::tolower((unsigned char)c);
            if (ext != ".wav") continue;
            std::vector<uint8_t> b;
            std::vector<int16_t> pcm;
            std::string err;
            if (!readFile(e.path(), b) || !decodeWav(b, pcm, err)) {
                std::fprintf(stderr, "Ignoré : %s (%s)\n", e.path().string().c_str(), err.c_str());
                continue;
            }
            std::string name = e.path().stem().u8string();  // UTF-8 (accents corrects sous Windows)
            sounds_[name] = makeSound(name, std::move(pcm));
        }
        applyOutputsLocked();
    }
    void shutdown() { out_.stop(); mon_.stop(); }

    // "started" | "stopped" | "not_found"
    std::string play(const std::string& name, const std::string& mode) {
        std::shared_ptr<Sound> s;
        {
            std::lock_guard<std::mutex> l(m_);
            auto it = sounds_.find(name);
            if (it == sounds_.end()) return "not_found";
            s = it->second;
        }
        bool playing = out_.mixer.isPlaying(s.get()) || mon_.mixer.isPlaying(s.get());
        if (playing && mode == "toggle") { stopSound(s.get()); return "stopped"; }
        if (mode == "restart") stopSound(s.get());
        if (out_.running()) out_.mixer.play(s);
        if (mon_.running()) mon_.mixer.play(s);
        return "started";
    }
    void stopSound(const Sound* s) { out_.mixer.stopSound(s); mon_.mixer.stopSound(s); }
    bool stop(const std::string& name) {
        if (name.empty()) { out_.mixer.stopAll(); mon_.mixer.stopAll(); return true; }
        std::lock_guard<std::mutex> l(m_);
        auto it = sounds_.find(name);
        if (it == sounds_.end()) return false;
        stopSound(it->second.get());
        return true;
    }

    bool addSound(const std::string& rawName, const std::vector<uint8_t>& bytes, std::string& err) {
        std::string name = sanitizeName(rawName);
        if (name.empty()) { err = "Nom invalide"; return false; }
        std::vector<int16_t> pcm;
        if (!decodeWav(bytes, pcm, err)) return false;
        std::lock_guard<std::mutex> l(m_);
        fs::path p = dir_ / fs::u8path(name + ".wav");
        {
            std::ofstream f(p, std::ios::binary | std::ios::trunc);
            if (!f) { err = "Écriture impossible"; return false; }
            f.write((const char*)bytes.data(), (std::streamsize)bytes.size());
        }
        auto old = sounds_.find(name);
        if (old != sounds_.end()) stopSound(old->second.get());
        sounds_[name] = makeSound(name, std::move(pcm));
        return true;
    }
    bool removeSound(const std::string& name) {
        std::lock_guard<std::mutex> l(m_);
        auto it = sounds_.find(name);
        if (it == sounds_.end()) return false;
        stopSound(it->second.get());
        std::error_code ec;
        fs::remove(dir_ / fs::u8path(name + ".wav"), ec);
        sounds_.erase(it);
        return true;
    }
    bool setSoundVolume(const std::string& name, float v) {
        std::lock_guard<std::mutex> l(m_);
        auto it = sounds_.find(name);
        if (it == sounds_.end()) return false;
        v = clampf(v, 0.f, 2.f);
        it->second->gain = v;
        gains_[name] = v;
        saveConfigLocked();
        return true;
    }
    void configure(const std::map<std::string, std::string>& q) {
        std::lock_guard<std::mutex> l(m_);
        bool restart = false;
        auto f = [&](const char* k, float& dst) {
            auto it = q.find(k);
            if (it != q.end()) try { dst = clampf(std::stof(it->second), 0.f, 2.f); } catch (...) {}
        };
        f("volume", outVol_);
        f("monitorVolume", monVol_);
        if (q.count("output") && q.at("output") != outDev_) { outDev_ = q.at("output"); restart = true; }
        if (q.count("monitor") && q.at("monitor") != monDev_) { monDev_ = q.at("monitor"); restart = true; }
        if (restart) applyOutputsLocked();
        out_.mixer.master = outVol_;
        mon_.mixer.master = monVol_;
        saveConfigLocked();
    }

    std::string stateJson() {
        std::lock_guard<std::mutex> l(m_);
        std::ostringstream o;
        o << "{\"sounds\":[";
        bool first = true;
        for (auto& kv : sounds_) {
            if (!first) o << ",";
            first = false;
            bool pl = out_.mixer.isPlaying(kv.second.get()) || mon_.mixer.isPlaying(kv.second.get());
            o << "{\"name\":" << jstr(kv.first) << ",\"seconds\":" << kv.second->seconds()
              << ",\"volume\":" << kv.second->gain.load() << ",\"playing\":" << (pl ? "true" : "false") << "}";
        }
        o << "],\"devices\":[";
        auto devs = listAudioDevices();
        for (size_t i = 0; i < devs.size(); ++i) o << (i ? "," : "") << jstr(devs[i]);
        o << "],\"output\":{\"device\":" << jstr(outDev_) << ",\"volume\":" << outVol_
          << ",\"running\":" << (out_.running() ? "true" : "false") << ",\"error\":" << jstr(out_.error()) << "}"
          << ",\"monitor\":{\"device\":" << jstr(monDev_) << ",\"volume\":" << monVol_
          << ",\"running\":" << (mon_.running() ? "true" : "false") << ",\"error\":" << jstr(mon_.error()) << "}}";
        return o.str();
    }
};
