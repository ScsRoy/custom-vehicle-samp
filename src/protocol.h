/*
 * Project: CustomVehClient & CustomVehServer
 * Copyright (c) 2026 ScsRoy. All Rights Reserved.
 * Proprietary and Confidential. Unauthorized copying is strictly prohibited.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace customveh::proto {

inline constexpr uint8_t  PACKET_ID        = 225; // 0xE1 (separate from OMP-CEF 220)
inline constexpr uint16_t PROTOCOL_VERSION = 1;

enum SubPacketId : uint8_t {
    PKT_CLIENT_HELLO     = 0x01, // C->S: [u8 225][u8 1][u16 protoVer=1]
    PKT_MODEL_SYNC_START = 0x02, // S->C: [u8 225][u8 2][u16 totalModels][u16 baseUrlLen][char baseUrl[len]]
    PKT_MODEL_DEF        = 0x03, // S->C: [u8 225][u8 3][u16 baseModelId][u16 customModelId][u32 dffCrc32][u32 txdCrc32][u8 dffNameLen][char dffName][u8 txdNameLen][char txdName]
    PKT_MODEL_SYNC_END   = 0x04, // S->C: [u8 225][u8 4]
    PKT_VEH_SET_MODEL    = 0x05, // S->C: [u8 225][u8 5][u16 vehicleId][u16 customModelId] (0 = default)
    PKT_CLIENT_READY     = 0x06, // C->S: [u8 225][u8 6][u16 loadedCount]
};

struct ModelSyncStart {
    uint16_t    totalModels = 0;
    std::string baseUrl;
};

struct ModelDef {
    uint16_t    baseModelId   = 0;
    uint16_t    customModelId = 0;
    uint32_t    dffCrc32      = 0;
    uint32_t    txdCrc32      = 0;
    std::string dffName;
    std::string txdName;
};

struct VehSetModel {
    uint16_t vehicleId     = 0;
    uint16_t customModelId = 0; // 0 = restore base/default model
};

// Little-endian safe binary reader with strict bounds validation.
class ByteReader {
public:
    ByteReader(const uint8_t* data, size_t size) noexcept
        : data_(data), size_(size), pos_(0) {}

    [[nodiscard]] size_t Remaining() const noexcept {
        return pos_ <= size_ ? (size_ - pos_) : 0;
    }

    template <typename T>
    bool Read(T& out) noexcept {
        if (Remaining() < sizeof(T)) {
            return false;
        }
        std::memcpy(&out, data_ + pos_, sizeof(T));
        pos_ += sizeof(T);
        return true;
    }

    bool ReadStringU8(std::string& out) {
        uint8_t len = 0;
        if (!Read(len) || Remaining() < len) {
            return false;
        }
        out.assign(reinterpret_cast<const char*>(data_ + pos_), len);
        pos_ += len;
        return true;
    }

    bool ReadStringU16(std::string& out) {
        uint16_t len = 0;
        if (!Read(len) || Remaining() < len) {
            return false;
        }
        out.assign(reinterpret_cast<const char*>(data_ + pos_), len);
        pos_ += len;
        return true;
    }

private:
    const uint8_t* data_;
    size_t         size_;
    size_t         pos_;
};

// Reject path traversal or invalid filesystem characters in server-provided asset filenames.
inline bool IsSafeAssetFilename(const std::string& name) {
    if (name.empty() || name.size() > 128) {
        return false;
    }
    if (name.find("..") != std::string::npos) {
        return false;
    }
    for (unsigned char c : name) {
        if (c < 0x20 || c == '/' || c == '\\' || c == ':' || c == '*' ||
            c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
            return false;
        }
    }
    return true;
}

inline bool ParseModelSyncStart(const uint8_t* payload, size_t len, ModelSyncStart& out) {
    ByteReader r(payload, len);
    return r.Read(out.totalModels) && r.ReadStringU16(out.baseUrl);
}

inline bool ParseModelDef(const uint8_t* payload, size_t len, ModelDef& out) {
    ByteReader r(payload, len);
    if (!r.Read(out.baseModelId) ||
        !r.Read(out.customModelId) ||
        !r.Read(out.dffCrc32) ||
        !r.Read(out.txdCrc32) ||
        !r.ReadStringU8(out.dffName) ||
        !r.ReadStringU8(out.txdName)) {
        return false;
    }
    return IsSafeAssetFilename(out.dffName) && IsSafeAssetFilename(out.txdName);
}

inline bool ParseVehSetModel(const uint8_t* payload, size_t len, VehSetModel& out) {
    ByteReader r(payload, len);
    return r.Read(out.vehicleId) && r.Read(out.customModelId);
}

inline std::vector<uint8_t> BuildClientHello(uint16_t protoVer = PROTOCOL_VERSION) {
    std::vector<uint8_t> buf(4);
    buf[0] = PACKET_ID;
    buf[1] = PKT_CLIENT_HELLO;
    std::memcpy(buf.data() + 2, &protoVer, sizeof(protoVer));
    return buf;
}

inline std::vector<uint8_t> BuildClientReady(uint16_t loadedCount) {
    std::vector<uint8_t> buf(4);
    buf[0] = PACKET_ID;
    buf[1] = PKT_CLIENT_READY;
    std::memcpy(buf.data() + 2, &loadedCount, sizeof(loadedCount));
    return buf;
}

} // namespace customveh::proto
