// SPDX-License-Identifier: GPL-3.0-or-later
//
// Runtime equivalent of tools/d5_extract/d5_make_blob.py: identify the D-50
// PCM ROMs by CRC32, decode the bit-permuted sign/log words to 16-bit
// samples, and produce the blob the engine reads. Runs once at plugin init,
// never on the audio thread.

#include "d50/d50_rom_decode.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>
#include <vector>

namespace d50 {
namespace {

constexpr uint32_t kPcmACrc = 0x1461C0FB;       // IC30, 256 KiB after folding
constexpr uint32_t kPcmBCrc = 0xE50599BF;       // IC29, 256 KiB after folding
constexpr uint32_t kPcmCombinedCrc = 0xE2AED2D9; // IC30 late board, A+B
constexpr size_t kPcmHalfBytes = 256 * 1024;
constexpr size_t kPcmCombinedBytes = 512 * 1024;
constexpr size_t kExpectedSamples = 262144;

uint32_t crc32(const uint8_t* data, size_t size) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

void fold(std::vector<uint8_t>& data) {
    while (data.size() >= 2) {
        const size_t half = data.size() / 2;
        if (data.size() % 2 != 0 ||
            std::memcmp(data.data(), data.data() + half, half) != 0) {
            break;
        }
        data.resize(half);
    }
}

bool read_file(const std::string& path, std::vector<uint8_t>& out) {
    struct stat st {};
    if (::stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return false;
    if (st.st_size <= 0 || st.st_size > (2 << 20)) return false;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    out.resize(static_cast<size_t>(st.st_size));
    const size_t got = std::fread(out.data(), 1, out.size(), f);
    std::fclose(f);
    if (got != out.size()) {
        out.clear();
        return false;
    }
    return true;
}

void build_lut(std::vector<int16_t>& lut) {
    lut.resize(65536);
    for (uint32_t raw = 0; raw < 65536; ++raw) {
        uint32_t o = raw & 0x8000u;
        o |= (raw << 8) & 0x4000u;
        o |= (raw >> 1) & 0x3F80u;
        o |= (raw << 1) & 0x007Eu;
        o |= (raw >> 7) & 0x0001u;
        const int mag = static_cast<int>(o & 0x7FFFu);
        const double amp = std::pow(2.0, (static_cast<double>(mag) - 32767.0) / 2048.0);
        const double value = (o & 0x8000u) ? -amp : amp;
        int sample = static_cast<int>(value * 32767.0);
        sample = std::clamp(sample, -32767, 32767);
        lut[raw] = static_cast<int16_t>(sample);
    }
}

bool decode_rom(const std::vector<uint8_t>& rom, const std::vector<int16_t>& lut,
                std::vector<int16_t>& out) {
    if ((rom.size() & 1u) != 0) return false;
    const size_t count = rom.size() / 2;
    out.reserve(out.size() + count);
    for (size_t i = 0; i < rom.size(); i += 2) {
        const uint16_t word = static_cast<uint16_t>(
            (static_cast<uint16_t>(rom[i]) << 8) | rom[i + 1]);
        out.push_back(lut[word]);
    }
    return true;
}

}  // namespace

bool decode_rom_pcm(const std::string& rom_dir, std::vector<int16_t>& out,
                    std::string* error) {
    out.clear();
    const auto fail = [&](const char* text) {
        if (error) *error = text;
        return false;
    };

    DIR* dir = ::opendir(rom_dir.c_str());
    if (!dir) {
        if (error) *error = "cannot open ROM folder: " + rom_dir;
        return false;
    }

    std::vector<uint8_t> pcm_a, pcm_b, combined;
    for (;;) {
        struct dirent* ent = ::readdir(dir);
        if (!ent) break;
        if (std::strcmp(ent->d_name, ".") == 0 ||
            std::strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        const std::string path = rom_dir + "/" + ent->d_name;
        std::vector<uint8_t> data;
        if (!read_file(path, data)) continue;
        fold(data);
        if (data.size() == kPcmHalfBytes) {
            const uint32_t crc = crc32(data.data(), data.size());
            if (crc == kPcmACrc) pcm_a = std::move(data);
            else if (crc == kPcmBCrc) pcm_b = std::move(data);
        } else if (data.size() == kPcmCombinedBytes) {
            const uint32_t crc = crc32(data.data(), data.size());
            if (crc == kPcmCombinedCrc) combined = std::move(data);
        }
    }
    ::closedir(dir);

    if (pcm_a.empty() || pcm_b.empty()) {
        if (combined.size() != kPcmCombinedBytes) {
            return fail("PCM ROM pair or combined PCM ROM not found");
        }
        std::vector<uint8_t> first(combined.begin(), combined.begin() + kPcmHalfBytes);
        std::vector<uint8_t> second(combined.begin() + kPcmHalfBytes, combined.end());
        pcm_a = std::move(first);
        pcm_b = std::move(second);
    }
    if (pcm_a.size() != kPcmHalfBytes || pcm_b.size() != kPcmHalfBytes) {
        return fail("unexpected PCM ROM size after folding");
    }

    std::vector<int16_t> lut;
    build_lut(lut);
    out.reserve(kExpectedSamples);
    if (!decode_rom(pcm_a, lut, out) || !decode_rom(pcm_b, lut, out)) {
        return fail("malformed PCM ROM data");
    }
    if (out.size() != kExpectedSamples) {
        return fail("decoded PCM size is not 262144 samples");
    }
    return true;
}

}  // namespace d50
