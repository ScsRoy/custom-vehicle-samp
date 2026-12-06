/*
 * Project: CustomVehClient & CustomVehServer
 * Copyright (c) 2026 ScsRoy. All Rights Reserved.
 * Proprietary and Confidential. Unauthorized copying is strictly prohibited.
 */

#pragma once

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <unordered_map>

namespace customveh_srv {

struct CachedAssetInfo {
    uint32_t              crc32    = 0;
    uint64_t              fileSize = 0;
    std::filesystem::path fullPath;
};

class Crc32Cache {
public:
    static std::string ToLowerAscii(const std::string& input);
    static bool        HasAllowedModelExtension(const std::string& filename);
    static bool        IsSafeModelFilename(const std::string& filename);

    // Scans modsDir for all .dff / .txd files, computes IEEE 802.3 CRC32 (64 KB chunks),
    // and replaces the cache map atomically. Returns the number of indexed files.
    int32_t Refresh(const std::filesystem::path& modsDir);

    // Case-insensitive CRC32 lookup.
    bool GetCrc32(const std::string& filename, uint32_t& outCrc) const;

    // Resolves a validated .dff/.txd filename to its cached full path & file size.
    bool ResolveAsset(const std::string& filename, CachedAssetInfo& outInfo) const;

    std::filesystem::path GetModsDir() const;

private:
    mutable std::mutex                               mutex_;
    std::filesystem::path                            modsDir_;
    std::unordered_map<std::string, CachedAssetInfo> entries_;
};

} // namespace customveh_srv
