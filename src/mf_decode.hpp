#pragma once
#include <cstdint>
#include <string>
#include <vector>

// Décode MP3, M4A/AAC, WMA, FLAC... avec Media Foundation (inclus dans Windows) vers stéréo 16 bits 48 kHz.
bool decodeWithMediaFoundation(const std::wstring& path, std::vector<int16_t>& out, std::string& err);
