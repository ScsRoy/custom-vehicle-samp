/*
 * Project: CustomVehClient & CustomVehServer
 * Copyright (c) 2026 ScsRoy. All Rights Reserved.
 * Proprietary and Confidential. Unauthorized copying is strictly prohibited.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>

namespace customveh::crc32 {

// IEEE 802.3 CRC32 (reflected polynomial 0xEDB88320).
uint32_t Update(uint32_t currentCrc, const void* data, size_t length) noexcept;
uint32_t Compute(const void* data, size_t length) noexcept;
bool     ComputeFile(const std::filesystem::path& filePath, uint32_t& outCrc);

} // namespace customveh::crc32
