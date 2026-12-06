/*
 * Project: CustomVehClient & CustomVehServer
 * Copyright (c) 2026 ScsRoy. All Rights Reserved.
 * Proprietary and Confidential. Unauthorized copying is strictly prohibited.
 */

#include "crc32_cache.h"

#include "crc32.h"
#include "server_logger.h"

#include <algorithm>
#include <cctype>

namespace customveh_srv {

std::string Crc32Cache::ToLowerAscii(const std::string& input) {
    std::string out = input;
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

bool Crc32Cache::HasAllowedModelExtension(const std::string& filename) {
    if (filename.size() < 5) {
        return false;
    }
    const std::string lower = ToLowerAscii(filename);
    return lower.ends_with(".dff") || lower.ends_with(".txd");
}

bool Crc32Cache::IsSafeModelFilename(const std::string& filename) {
    if (filename.empty() || filename.size() > 128) {
        return false;
    }
    if (filename.find("..") != std::string::npos) {
        return false;
    }
    for (unsigned char c : filename) {
        if (c < 0x20 || c == '/' || c == '\\' || c == ':' || c == '*' ||
            c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
            return false;
        }
    }
    return HasAllowedModelExtension(filename);
}

int32_t Crc32Cache::Refresh(const std::filesystem::path& modsDir) {
    std::unordered_map<std::string, CachedAssetInfo> fresh;
    std::error_code ec;

    if (!std::filesystem::exists(modsDir, ec) || !std::filesystem::is_directory(modsDir, ec)) {
        ServerLogger::Warn("Mods directory '%s' does not exist or is not a directory",
                           modsDir.string().c_str());
        std::lock_guard<std::mutex> lock(mutex_);
        modsDir_ = modsDir;
        entries_.clear();
        return 0;
    }

    for (const auto& dirEntry : std::filesystem::directory_iterator(modsDir, ec)) {
        if (ec) {
            break;
        }
        std::error_code fileEc;
        if (!dirEntry.is_regular_file(fileEc) || fileEc) {
            continue;
        }

        const std::filesystem::path entryPath = dirEntry.path();
        const std::string fileName            = entryPath.filename().string();
        if (!IsSafeModelFilename(fileName)) {
            continue;
        }

        uint32_t crc = 0;
        if (!customveh::crc32::ComputeFile(entryPath, crc)) {
            ServerLogger::Warn("Failed to compute CRC32 for '%s'", entryPath.string().c_str());
            continue;
        }

        const uint64_t fsize = dirEntry.file_size(fileEc);
        if (fileEc) {
            continue;
        }

        const std::string key = ToLowerAscii(fileName);
        fresh[key]            = CachedAssetInfo{crc, fsize, entryPath};
        ServerLogger::FileInfo("Indexed '%s' (size=%llu bytes, CRC32=0x%08X)",
                               fileName.c_str(),
                               static_cast<unsigned long long>(fsize),
                               crc);
    }

    const int32_t count = static_cast<int32_t>(fresh.size());
    {
        std::lock_guard<std::mutex> lock(mutex_);
        modsDir_ = modsDir;
        entries_ = std::move(fresh);
    }

    ServerLogger::Info("CRC32 cache refreshed for '%s': %d .dff/.txd file(s) indexed",
                       modsDir.string().c_str(), count);
    return count;
}

bool Crc32Cache::GetCrc32(const std::string& filename, uint32_t& outCrc) const {
    const std::string key = ToLowerAscii(filename);
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = entries_.find(key);
    if (it == entries_.end()) {
        return false;
    }
    outCrc = it->second.crc32;
    return true;
}

bool Crc32Cache::ResolveAsset(const std::string& filename, CachedAssetInfo& outInfo) const {
    if (!IsSafeModelFilename(filename)) {
        return false;
    }
    const std::string key = ToLowerAscii(filename);
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = entries_.find(key);
    if (it == entries_.end()) {
        return false;
    }
    outInfo = it->second;
    return true;
}

std::filesystem::path Crc32Cache::GetModsDir() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return modsDir_;
}

} // namespace customveh_srv
