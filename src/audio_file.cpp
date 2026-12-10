// Backend de test (hors Windows) : écrit la sortie dans test_out_<tag>.wav en temps réel.
#include "audio.hpp"

#include <chrono>
#include <cstring>
#include <fstream>
#include <thread>

std::vector<std::string> listAudioDevices() { return {"Fichier de test (Linux)"}; }

namespace {
class FileBackend : public AudioBackend {
    std::ofstream f_;
    uint32_t bytes_ = 0;
    std::string path_;

    static void put32(std::ofstream& f, uint32_t v) { f.write((const char*)&v, 4); }
    static void put16(std::ofstream& f, uint16_t v) { f.write((const char*)&v, 2); }
    void header() {
        f_.seekp(0);
        f_.write("RIFF", 4); put32(f_, 36 + bytes_); f_.write("WAVEfmt ", 8);
        put32(f_, 16); put16(f_, 1); put16(f_, 2); put32(f_, kRate); put32(f_, kRate * 4); put16(f_, 4); put16(f_, 16);
        f_.write("data", 4); put32(f_, bytes_);
    }

public:
    explicit FileBackend(std::string tag) : path_("test_out_" + tag + ".wav") {}
    ~FileBackend() override { close(); }
    bool open(const std::string&, std::string& err) override {
        f_.open(path_, std::ios::binary | std::ios::trunc);
        if (!f_) { err = "Impossible d'écrire " + path_; return false; }
        header();
        return true;
    }
    void write(const int16_t* s, size_t frames) override {
        if (!f_.is_open()) return;
        f_.write((const char*)s, (std::streamsize)(frames * 4));
        bytes_ += (uint32_t)(frames * 4);
        std::this_thread::sleep_for(std::chrono::microseconds(frames * 1000000ULL / kRate));
    }
    void close() override {
        if (f_.is_open()) { header(); f_.close(); }
    }
};
}  // namespace

std::unique_ptr<AudioBackend> makeAudioBackend(const std::string& tag) {
    return std::make_unique<FileBackend>(tag);
}
