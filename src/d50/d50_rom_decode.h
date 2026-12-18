// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace d50 {

// Decode the two D-50 PCM ROM images (A=IC30, B=IC29) or a combined image
// into the 262144-sample 16-bit blob the engine consumes. Files are found
// by content (CRC32), not by name, and doubled 512 KiB dumps are folded.
bool decode_rom_pcm(const std::string& rom_dir, std::vector<int16_t>& out,
                    std::string* error = nullptr);

}  // namespace d50
