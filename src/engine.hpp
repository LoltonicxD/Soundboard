#pragma once
// Bibliothèque de sons, mixeur, sorties audio, réglages.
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
        for (size_t i = v_.size(); i-- > 0;) if (v_[i].s.get() == s) v_.erase(v_.begin() + (long)i);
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
            if (v.pos >= total) v_.erase(v_.begin() + (long)i);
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
    void clearError() { std::lock_guard<std::mutex> l(em_); error_.clear(); }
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
    while (!o.empty() && (o.front() == '.' || o.front() == ' ')) o.erase(o.begin());
    while (!o.empty() && (o.back() == '.' || o.back() == ' ')) o.pop_back();
    size_t p;
    while ((p = o.find("..")) != std::string::npos) o.replace(p, 2, "_");
    if (o.size() > 80) o.resize(80);
    return o;
}

// Raccourci clavier global : mods = combinaison de MOD_ALT(1) MOD_CONTROL(2) MOD_SHIFT(4), vk = touche virtuelle.
struct Hotkey {
    unsigned mods = 0, vk = 0;
    bool valid() const { return vk != 0; }
};
struct SoundInfo {
    std::string name;
    double seconds = 0;
    float volume = 1.f;
    bool playing = false;
    Hotkey hk;
};
struct Settings {
    std::string outDev, monDev, outErr, monErr;
    float outVol = 1.f, monVol = 1.f;
    bool outRunning = false, monRunning = false;
    Hotkey stopHk;
};

class Engine {
    fs::path base_, dir_;
    std::mutex m_;
    std::map<std::string, std::shared_ptr<Sound>> sounds_;
    std::map<std::string, float> gains_;
    std::map<std::string, Hotkey> hotkeys_;
    Hotkey stopHk_;
    Output out_{"output"}, mon_{"monitor"};
    std::string outDev_, monDev_;
    float outVol_ = 1.f, monVol_ = 1.f;

    static float clampf(float v, float lo, float hi) { return std::max(lo, std::min(hi, v)); }

    static std::string hkStr(const Hotkey& h) { return std::to_string(h.mods) + "," + std::to_string(h.vk); }
    static bool hkParse(const std::string& s, Hotkey& h) {
        size_t c = s.find(',');
        if (c == std::string::npos) return false;
        try { h.mods = (unsigned)std::stoul(s.substr(0, c)); h.vk = (unsigned)std::stoul(s.substr(c + 1)); } catch (...) { return false; }
        return h.vk != 0;
    }
    void saveConfigLocked() {
        std::ofstream f(base_ / "soundboard.cfg", std::ios::trunc);
        f << "output=" << outDev_ << "\nmonitor=" << monDev_ << "\nvolume=" << outVol_ << "\nmonvolume=" << monVol_ << "\n";
        if (stopHk_.valid()) f << "hkstop=" << hkStr(stopHk_) << "\n";
        for (auto& g : gains_) f << "sv." << g.first << "=" << g.second << "\n";
        for (auto& h : hotkeys_) if (h.second.valid()) f << "hk." << h.first << "=" << hkStr(h.second) << "\n";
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
                else if (k == "hkstop") hkParse(v, stopHk_);
                else if (k.rfind("sv.", 0) == 0) gains_[k.substr(3)] = clampf(std::stof(v), 0.f, 2.f);
                else if (k.rfind("hk.", 0) == 0) { Hotkey h; if (hkParse(v, h)) hotkeys_[k.substr(3)] = h; }
            } catch (...) {}
        }
    }
    void applyOutputsLocked() {
        out_.mixer.master = outVol_;
        mon_.mixer.master = monVol_;
        out_.start(outDev_);
        if (monDev_.empty()) { mon_.stop(); mon_.clearError(); } else mon_.start(monDev_);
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

    std::string dataDir() const { return base_.u8string(); }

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
            std::string name = e.path().stem().u8string();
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

    // Ajoute un son (PCM stéréo 48 kHz déjà décodé). Renvoie le nom final (suffixe " (2)" si le nom existe déjà).
    bool addPcm(const std::string& rawName, std::vector<int16_t>&& pcm, std::string& finalName, std::string& err) {
        std::string base = sanitizeName(rawName);
        if (base.empty()) base = "son";
        if (pcm.empty()) { err = "Son vide"; return false; }
        std::lock_guard<std::mutex> l(m_);
        std::string name = base;
        for (int i = 2; sounds_.count(name) && i < 1000; ++i) name = base + " (" + std::to_string(i) + ")";
        auto bytes = encodeWav16(pcm);
        std::ofstream f(dir_ / fs::u8path(name + ".wav"), std::ios::binary | std::ios::trunc);
        if (!f) { err = "Écriture impossible dans " + dir_.string(); return false; }
        f.write((const char*)bytes.data(), (std::streamsize)bytes.size());
        f.close();
        sounds_[name] = makeSound(name, std::move(pcm));
        finalName = name;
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
        gains_.erase(name);
        hotkeys_.erase(name);
        saveConfigLocked();
        return true;
    }
    bool setSoundVolume(const std::string& name, float v, bool save = true) {
        std::lock_guard<std::mutex> l(m_);
        auto it = sounds_.find(name);
        if (it == sounds_.end()) return false;
        v = clampf(v, 0.f, 2.f);
        it->second->gain = v;
        gains_[name] = v;
        if (save) saveConfigLocked();
        return true;
    }
    bool setHotkey(const std::string& name, Hotkey h) {
        std::lock_guard<std::mutex> l(m_);
        if (!sounds_.count(name)) return false;
        if (h.valid()) hotkeys_[name] = h; else hotkeys_.erase(name);
        saveConfigLocked();
        return true;
    }
    void setStopHotkey(Hotkey h) {
        std::lock_guard<std::mutex> l(m_);
        stopHk_ = h;
        saveConfigLocked();
    }
    void setOutput(const std::string& dev) {
        std::lock_guard<std::mutex> l(m_);
        if (dev == outDev_) return;
        outDev_ = dev;
        applyOutputsLocked();
        saveConfigLocked();
    }
    void setMonitor(const std::string& dev) {
        std::lock_guard<std::mutex> l(m_);
        if (dev == monDev_) return;
        monDev_ = dev;
        applyOutputsLocked();
        saveConfigLocked();
    }
    void setOutVolume(float v, bool save = true) {
        std::lock_guard<std::mutex> l(m_);
        outVol_ = clampf(v, 0.f, 2.f);
        out_.mixer.master = outVol_;
        if (save) saveConfigLocked();
    }
    void setMonVolume(float v, bool save = true) {
        std::lock_guard<std::mutex> l(m_);
        monVol_ = clampf(v, 0.f, 2.f);
        mon_.mixer.master = monVol_;
        if (save) saveConfigLocked();
    }

    std::vector<SoundInfo> list() {
        std::lock_guard<std::mutex> l(m_);
        std::vector<SoundInfo> v;
        for (auto& kv : sounds_) {
            SoundInfo i;
            i.name = kv.first;
            i.seconds = kv.second->seconds();
            i.volume = kv.second->gain.load();
            i.playing = out_.mixer.isPlaying(kv.second.get()) || mon_.mixer.isPlaying(kv.second.get());
            auto h = hotkeys_.find(kv.first);
            if (h != hotkeys_.end()) i.hk = h->second;
            v.push_back(std::move(i));
        }
        return v;
    }
    Settings settings() {
        std::lock_guard<std::mutex> l(m_);
        Settings s;
        s.outDev = outDev_; s.monDev = monDev_; s.outVol = outVol_; s.monVol = monVol_;
        s.outErr = out_.error(); s.monErr = mon_.error();
        s.outRunning = out_.running(); s.monRunning = mon_.running();
        s.stopHk = stopHk_;
        return s;
    }

    std::string stateJson() {
        auto sounds = list();
        auto st = settings();
        std::ostringstream o;
        o << "{\"sounds\":[";
        for (size_t i = 0; i < sounds.size(); ++i) {
            if (i) o << ",";
            o << "{\"name\":" << jstr(sounds[i].name) << ",\"seconds\":" << sounds[i].seconds << ",\"volume\":" << sounds[i].volume
              << ",\"playing\":" << (sounds[i].playing ? "true" : "false") << "}";
        }
        o << "],\"devices\":[";
        auto devs = listAudioDevices();
        for (size_t i = 0; i < devs.size(); ++i) o << (i ? "," : "") << jstr(devs[i]);
        o << "],\"output\":{\"device\":" << jstr(st.outDev) << ",\"volume\":" << st.outVol << ",\"running\":" << (st.outRunning ? "true" : "false")
          << ",\"error\":" << jstr(st.outErr) << "},\"monitor\":{\"device\":" << jstr(st.monDev) << ",\"volume\":" << st.monVol
          << ",\"running\":" << (st.monRunning ? "true" : "false") << ",\"error\":" << jstr(st.monErr) << "}}";
        return o.str();
    }
};
