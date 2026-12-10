#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

constexpr int kRate = 48000;     // fréquence interne et de sortie
constexpr size_t kChunk = 480;   // 10 ms par bloc

// Sortie audio stéréo 16 bits / 48 kHz. write() bloque jusqu'à ce que le bloc soit accepté.
struct AudioBackend {
    virtual ~AudioBackend() = default;
    // match : morceau du nom du périphérique ("" = périphérique par défaut)
    virtual bool open(const std::string& match, std::string& err) = 0;
    virtual void write(const int16_t* stereo, size_t frames) = 0;
    virtual void close() = 0;
};

std::vector<std::string> listAudioDevices();
std::unique_ptr<AudioBackend> makeAudioBackend(const std::string& tag);
