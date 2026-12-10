// Sortie audio Windows via waveOut (winmm). Aucune bibliothèque externe.
#include "audio.hpp"

#include <windows.h>
#include <mmsystem.h>

#include <algorithm>
#include <cctype>
#include <cstring>

static std::string lower(std::string s) {
    for (auto& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

std::vector<std::string> listAudioDevices() {
    std::vector<std::string> v;
    UINT n = waveOutGetNumDevs();
    for (UINT i = 0; i < n; ++i) {
        WAVEOUTCAPSA caps;
        if (waveOutGetDevCapsA(i, &caps, sizeof caps) == MMSYSERR_NOERROR) v.emplace_back(caps.szPname);
    }
    return v;
}

namespace {
class WaveOutBackend : public AudioBackend {
    static constexpr int NB = 4;
    HWAVEOUT h_ = nullptr;
    HANDLE ev_ = nullptr;
    WAVEHDR hdr_[NB];
    std::vector<int16_t> buf_[NB];
    bool queued_[NB] = {};
    bool prepared_ = false;

public:
    ~WaveOutBackend() override { close(); }

    bool open(const std::string& match, std::string& err) override {
        UINT id = WAVE_MAPPER;
        if (!match.empty()) {
            bool found = false;
            UINT n = waveOutGetNumDevs();
            for (UINT i = 0; i < n; ++i) {
                WAVEOUTCAPSA caps;
                if (waveOutGetDevCapsA(i, &caps, sizeof caps) != MMSYSERR_NOERROR) continue;
                if (lower(caps.szPname).find(lower(match)) != std::string::npos) { id = i; found = true; break; }
            }
            if (!found) { err = "Périphérique introuvable : " + match; return false; }
        }
        WAVEFORMATEX wf{};
        wf.wFormatTag = WAVE_FORMAT_PCM;
        wf.nChannels = 2;
        wf.nSamplesPerSec = kRate;
        wf.wBitsPerSample = 16;
        wf.nBlockAlign = 4;
        wf.nAvgBytesPerSec = kRate * 4;
        ev_ = CreateEventA(nullptr, FALSE, FALSE, nullptr);
        MMRESULT r = waveOutOpen(&h_, id, &wf, (DWORD_PTR)ev_, 0, CALLBACK_EVENT);
        if (r != MMSYSERR_NOERROR) {
            err = "waveOutOpen a échoué (code " + std::to_string((int)r) + ")";
            CloseHandle(ev_); ev_ = nullptr; h_ = nullptr;
            return false;
        }
        for (int i = 0; i < NB; ++i) {
            buf_[i].assign(kChunk * 2, 0);
            std::memset(&hdr_[i], 0, sizeof(WAVEHDR));
            hdr_[i].lpData = (LPSTR)buf_[i].data();
            hdr_[i].dwBufferLength = (DWORD)(buf_[i].size() * sizeof(int16_t));
            waveOutPrepareHeader(h_, &hdr_[i], sizeof(WAVEHDR));
            queued_[i] = false;
        }
        prepared_ = true;
        return true;
    }

    void write(const int16_t* stereo, size_t frames) override {
        if (!h_) return;
        for (int tries = 0; tries < 40; ++tries) {
            for (int i = 0; i < NB; ++i) {
                if (!queued_[i] || (hdr_[i].dwFlags & WHDR_DONE)) {
                    std::memcpy(buf_[i].data(), stereo, frames * 2 * sizeof(int16_t));
                    hdr_[i].dwBufferLength = (DWORD)(frames * 2 * sizeof(int16_t));
                    if (waveOutWrite(h_, &hdr_[i], sizeof(WAVEHDR)) == MMSYSERR_NOERROR) queued_[i] = true;
                    return;
                }
            }
            WaitForSingleObject(ev_, 50);
        }
        // périphérique bloqué : on abandonne ce bloc plutôt que de figer le programme
    }

    void close() override {
        if (h_) {
            waveOutReset(h_);
            if (prepared_)
                for (int i = 0; i < NB; ++i) waveOutUnprepareHeader(h_, &hdr_[i], sizeof(WAVEHDR));
            waveOutClose(h_);
            h_ = nullptr;
            prepared_ = false;
        }
        if (ev_) { CloseHandle(ev_); ev_ = nullptr; }
    }
};
}  // namespace

std::unique_ptr<AudioBackend> makeAudioBackend(const std::string&) {
    return std::make_unique<WaveOutBackend>();
}
