/*
 * Project: CustomVehClient & CustomVehServer
 * Copyright (c) 2026 ScsRoy. All Rights Reserved.
 * Proprietary and Confidential. Unauthorized copying is strictly prohibited.
 */

#pragma once

#include <cstdint>
#include <string>

namespace customveh {

enum class SampVersion {
    Unknown,
    V037_R1,
    V037_R3_1,
    V037_R4,
    V037_R5,
    V03DL_R1
};

struct SampOffsets {
    uint32_t entryPoint            = 0;
    uint32_t refNetGame            = 0;
    uint32_t rakClientOffset       = 0;
    uint32_t handleRpcPacket       = 0;
    uint32_t allocPacket           = 0;
    uint32_t offsetPackets         = 0;
    uint32_t writeLock             = 0;
    uint32_t writeUnlock           = 0;
    uint32_t refChat               = 0;
    uint32_t chatAddMessage        = 0;
    uint32_t netGamePoolsOffset    = 0; // CNetGame::m_pPools
    uint32_t poolsVehicleOffset    = 0; // CNetGame::Pools::m_pVehicle
    uint32_t netGameGetVehiclePool = 0;
    uint32_t netGameGetState       = 0;
    uint32_t vehPoolCreate         = 0;
    uint32_t vehPoolDelete         = 0;
    uint32_t vehPoolGet            = 0;
    uint32_t vehPoolDoesExist      = 0;
    int32_t  gameStateConnected    = 0;
};

struct SampVehicleLookup {
    void*       vehPool  = nullptr;
    void*       sampVeh  = nullptr;
    void*       gtaVeh   = nullptr;
    bool        notEmpty = false;
    const char* source   = "none";
};

#pragma pack(push, 1)
// Identical packed layout across SA-MP 0.3.7 (R1/R3-1/R5) and 0.3.DL-R1 (verified against SAMP-API).
struct SampVehicleInfo {
    uint16_t id;
    int32_t  modelId;
    float    posX;
    float    posY;
    float    posZ;
    float    rotation;
    uint8_t  primaryColor;
    uint8_t  secondaryColor;
    float    health;
    int8_t   interior;
    int32_t  doorDamageStatus;
    int32_t  panelDamageStatus;
    int8_t   lightDamageStatus;
    bool     doorsLocked;
    bool     hasSiren;
};
#pragma pack(pop)

static_assert(sizeof(SampVehicleInfo) == 0x28, "SampVehicleInfo layout mismatch");

class SampCompat {
public:
    static bool Detect();

    static SampVersion        GetVersion() noexcept;
    static const char*        GetVersionName() noexcept;
    static uintptr_t          GetBaseAddress() noexcept;
    static uint32_t           GetEntryPoint() noexcept;
    static const SampOffsets& GetOffsets() noexcept;
    static bool               HasFullPoolSupport() noexcept;

    // GTA SA 1.0 US global game state (0xC8D4C0): 9 == GS_PLAYING_GAME.
    static int32_t GetGtaGameState() noexcept;
    static bool    IsGtaGameReady() noexcept;

    // Must be called on the main game thread after IsGtaGameReady() == true.
    static void* GetNetGame() noexcept;
    static void* GetRakClient() noexcept;
    static bool  IsRakClientReady() noexcept;
    static void* GetVehiclePool() noexcept;
    static bool  IsConnectedToServer() noexcept;

    // Detailed lookup returning CVehiclePool*, samp::CVehicle*, and GTA SA ::CVehicle*.
    // Uses direct verified CVehiclePool struct arrays (m_pObject +0x1134, m_bNotEmpty +0x3074,
    // m_pGameObject +0x4FB4) with fallback to samp::CVehicle (+0x4C / +0x40) and pool getters.
    static bool  LookupVehicle(uint16_t vehicleId, SampVehicleLookup& out, void* knownVehPool = nullptr) noexcept;
    static void* GetGtaVehicleById(uint16_t vehicleId) noexcept;

    // Thread-safe queue for in-game SA-MP chat messages; FlushChatQueue() MUST run on main game thread.
    static void EnqueueChatMessage(uint32_t argbColor, const std::string& text);
    static void FlushChatQueue();
    static void ClearChatQueue();
};

} // namespace customveh
