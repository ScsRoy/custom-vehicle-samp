/*
 * Project: CustomVehClient & CustomVehServer
 * Copyright (c) 2026 ScsRoy. All Rights Reserved.
 * Proprietary and Confidential. Unauthorized copying is strictly prohibited.
 */

#include "crc32.h"

#include <array>
#include <fstream>

namespace customveh::crc32 {

namespace {

constexpr uint32_t kPoly = 0xEDB88320u;

constexpr std::array<uint32_t, 256> BuildTable() noexcept {
    std::array<uint32_t, 256> table{};
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t c = i;
        for (int k = 0; k < 8; ++k) {
            c = (c & 1u) ? (kPoly ^ (c >> 1u)) : (c >> 1u);
        }
        table[i] = c;
    }
    return table;
}

constexpr auto kTable = BuildTable();

} // namespace

uint32_t Update(uint32_t currentCrc, const void* data, size_t length) noexcept {
    const auto* bytes = static_cast<const uint8_t*>(data);
    uint32_t crc = currentCrc ^ 0xFFFFFFFFu;
    for (size_t i = 0; i < length; ++i) {
        crc = kTable[(crc ^ bytes[i]) & 0xFFu] ^ (crc >> 8u);
    }
    return crc ^ 0xFFFFFFFFu;
}

uint32_t Compute(const void* data, size_t length) noexcept {
    return Update(0u, data, length);
}

bool ComputeFile(const std::filesystem::path& filePath, uint32_t& outCrc) {
    std::ifstream file(filePath, std::ios::binary);
    if (!file.is_open()) {
        return false;
    }

    std::array<char, 65536> buffer{};
    uint32_t crc = 0u;
    while (file.good()) {
        file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const std::streamsize n = file.gcount();
        if (n > 0) {
            crc = Update(crc, buffer.data(), static_cast<size_t>(n));
        }
    }

    if (file.bad()) {
        return false;
    }

    outCrc = crc;
    return true;
}

} // namespace customveh::crc32
