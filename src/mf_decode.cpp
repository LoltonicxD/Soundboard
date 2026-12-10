#include "mf_decode.hpp"

#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>

#include <cstdio>
#include <cstring>

#include "wav.hpp"

namespace {
template <class T>
struct Com {
    T* p = nullptr;
    Com() = default;
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
    ~Com() { if (p) p->Release(); }
    T** operator&() { return &p; }
    T* operator->() { return p; }
};

std::string hrMsg(const char* what, HRESULT hr) {
    char b[160];
    std::snprintf(b, sizeof b, "%s (code 0x%08lX)", what, (unsigned long)hr);
    return b;
}
}  // namespace

bool decodeWithMediaFoundation(const std::wstring& path, std::vector<int16_t>& out, std::string& err) {
    HRESULT hr = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    if (FAILED(hr)) { err = hrMsg("Media Foundation indisponible", hr); return false; }
    struct Guard { ~Guard() { MFShutdown(); } } guard;

    const DWORD kAudio = (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM;
    Com<IMFSourceReader> rd;
    hr = MFCreateSourceReaderFromURL(path.c_str(), nullptr, &rd);
    if (FAILED(hr)) { err = hrMsg("Fichier illisible ou format non géré", hr); return false; }
    rd->SetStreamSelection((DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
    rd->SetStreamSelection(kAudio, TRUE);

    Com<IMFMediaType> want;
    MFCreateMediaType(&want);
    want->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    want->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
    hr = rd->SetCurrentMediaType(kAudio, nullptr, want.p);
    if (FAILED(hr)) { err = hrMsg("Piste audio non décodable", hr); return false; }

    UINT32 ch = 0, rate = 0;
    auto readType = [&]() {
        Com<IMFMediaType> t;
        if (SUCCEEDED(rd->GetCurrentMediaType(kAudio, &t))) {
            t->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &ch);
            t->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
        }
    };
    readType();
    if (ch < 1 || rate < 1000) { err = "Format audio inconnu"; return false; }
    const size_t maxFloats = (size_t)rate * ch * 600;  // 10 minutes maximum

    std::vector<float> data;
    for (;;) {
        DWORD flags = 0;
        Com<IMFSample> s;
        hr = rd->ReadSample(kAudio, 0, nullptr, &flags, nullptr, &s);
        if (FAILED(hr) || (flags & MF_SOURCE_READERF_ERROR)) { err = hrMsg("Erreur de lecture du fichier", hr); return false; }
        if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) {
            if (!data.empty()) { err = "Le format change en cours de fichier"; return false; }
            readType();
        }
        if (s.p) {
            Com<IMFMediaBuffer> b;
            if (SUCCEEDED(s->ConvertToContiguousBuffer(&b))) {
                BYTE* p = nullptr;
                DWORD len = 0;
                if (SUCCEEDED(b->Lock(&p, nullptr, &len))) {
                    size_t n = len / sizeof(float), old = data.size();
                    data.resize(old + n);
                    std::memcpy(&data[old], p, n * sizeof(float));
                    b->Unlock();
                }
            }
        }
        if (data.size() > maxFloats) { err = "Son trop long (10 minutes maximum)"; return false; }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
    }
    const size_t frames = data.size() / ch;
    if (frames == 0) { err = "Fichier audio vide"; return false; }
    toStereo48k([&](size_t f, int c) { return data[f * ch + (size_t)c]; }, frames, (int)ch, rate, out);
    return true;
}
