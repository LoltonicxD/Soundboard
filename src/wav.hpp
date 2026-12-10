#pragma once
// WAV : décodage (PCM 8/16/24/32 bits ou float 32, mono/stéréo/multi) et conversion en stéréo 16 bits 48 kHz.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "audio.hpp"

inline uint32_t rd32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
inline uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }

// sample(frame, canal) -> float [-1,1] ; rééchantillonne (linéaire) vers 48 kHz stéréo int16.
template <class F>
inline void toStereo48k(F&& sample, size_t frames, int ch, uint32_t rate, std::vector<int16_t>& out) {
    size_t of = (size_t)((double)frames * kRate / rate + 0.5);
    if (of < 1) of = 1;
    out.assign(of * 2, 0);
    for (size_t i = 0; i < of; ++i) {
        double s = (double)i * rate / kRate;
        size_t i0 = (size_t)s;
        double fr = s - (double)i0;
        if (i0 >= frames) { i0 = frames - 1; fr = 0; }
        size_t i1 = std::min(i0 + 1, frames - 1);
        for (int c = 0; c < 2; ++c) {
            int sc = (ch >= 2) ? c : 0;
            float a = sample(i0, sc), b = sample(i1, sc);
            if (!(a == a)) a = 0.f;
            if (!(b == b)) b = 0.f;
            float v = a + (b - a) * (float)fr;
            v = std::max(-1.f, std::min(1.f, v));
            out[i * 2 + c] = (int16_t)std::lrintf(v * 32767.f);
        }
    }
}

inline bool decodeWav(const std::vector<uint8_t>& b, std::vector<int16_t>& out, std::string& err) {
    if (b.size() < 12 || std::memcmp(b.data(), "RIFF", 4) || std::memcmp(b.data() + 8, "WAVE", 4)) {
        err = "Ce n'est pas un fichier WAV";
        return false;
    }
    uint16_t tag = 0, ch = 0, bits = 0;
    uint32_t rate = 0;
    const uint8_t* data = nullptr;
    size_t dlen = 0;
    bool fmt = false;
    size_t pos = 12;
    while (pos + 8 <= b.size()) {
        uint32_t sz = rd32(&b[pos + 4]);
        const uint8_t* body = &b[pos] + 8;
        size_t avail = b.size() - (pos + 8);
        if (!std::memcmp(&b[pos], "fmt ", 4) && sz >= 16 && avail >= 16) {
            tag = rd16(body); ch = rd16(body + 2); rate = rd32(body + 4); bits = rd16(body + 14);
            if (tag == 0xFFFE && sz >= 26 && avail >= 26) tag = rd16(body + 24);
            fmt = true;
        } else if (!std::memcmp(&b[pos], "data", 4)) {
            data = body;
            dlen = std::min<size_t>(sz, avail);
        }
        size_t adv = (size_t)sz + (sz & 1);
        if (adv > avail) break;
        pos += 8 + adv;
    }
    if (!fmt || !data) { err = "WAV incomplet"; return false; }
    const bool isFloat = (tag == 3);
    if (!((tag == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32)) || (isFloat && bits == 32))) {
        err = "Format WAV non géré (PCM 8/16/24/32 bits ou float 32 uniquement)";
        return false;
    }
    if (ch < 1 || rate < 1000 || rate > 400000) { err = "En-tête WAV invalide"; return false; }
    const size_t bps = bits / 8;
    const size_t frames = dlen / (bps * ch);
    if (frames == 0) { err = "WAV vide"; return false; }

    auto sample = [&](size_t f, int c) -> float {
        const uint8_t* p = data + (f * ch + c) * bps;
        switch (bits) {
            case 8: return ((int)p[0] - 128) / 128.f;
            case 16: return (int16_t)rd16(p) / 32768.f;
            case 24: {
                int32_t v = (int32_t)(((uint32_t)p[0] << 8) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 24));
                return (v >> 8) / 8388608.f;
            }
            default:
                if (isFloat) { float x; std::memcpy(&x, p, 4); return x; }
                return (int32_t)rd32(p) / 2147483648.f;
        }
    };
    toStereo48k(sample, frames, ch, rate, out);
    return true;
}

// WAV 16 bits stéréo 48 kHz
inline std::vector<uint8_t> encodeWav16(const std::vector<int16_t>& pcm) {
    const uint32_t dataBytes = (uint32_t)(pcm.size() * 2);
    std::vector<uint8_t> b(44 + dataBytes);
    auto w32 = [&](size_t o, uint32_t v) { for (int i = 0; i < 4; ++i) b[o + i] = (uint8_t)(v >> (8 * i)); };
    auto w16 = [&](size_t o, uint16_t v) { b[o] = (uint8_t)v; b[o + 1] = (uint8_t)(v >> 8); };
    std::memcpy(&b[0], "RIFF", 4); w32(4, 36 + dataBytes); std::memcpy(&b[8], "WAVEfmt ", 8);
    w32(16, 16); w16(20, 1); w16(22, 2); w32(24, kRate); w32(28, kRate * 4); w16(32, 4); w16(34, 16);
    std::memcpy(&b[36], "data", 4); w32(40, dataBytes);
    for (size_t i = 0; i < pcm.size(); ++i) w16(44 + i * 2, (uint16_t)pcm[i]);
    return b;
}
