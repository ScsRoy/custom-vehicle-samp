/*
 * Project: CustomVehClient & CustomVehServer
 * Copyright (c) 2026 ScsRoy. All Rights Reserved.
 * Proprietary and Confidential. Unauthorized copying is strictly prohibited.
 */

#include "samp_compat.h"

#include "logger.h"

#include <Windows.h>

#include <deque>
#include <mutex>

namespace customveh {

namespace {

SampVersion g_version    = SampVersion::Unknown;
uintptr_t   g_sampBase   = 0;
uint32_t    g_entryPoint = 0;
SampOffsets g_offsets{};

struct QueuedChatMsg {
    uint32_t    color;
    std::string text;
};

std::mutex                g_chatMutex;
std::deque<QueuedChatMsg> g_chatQueue;

// GTA SA 1.0 US global system state (eSystemState::GS_PLAYING_GAME == 9)
constexpr uintptr_t kGtaGameStateAddr = 0xC8D4C0;
constexpr int32_t   kGtaStatePlaying  = 9;

// Verified packed CVehiclePool array offsets across SA-MP 0.3.7-R1, R3-1, R5-1, and 0.3.DL-R1:
// +0x0000 int m_nCount (4)
// +0x0004 waiting.m_entry[100] (4000) + waiting.m_bNotEmpty[100] (400) -> +0x1134
// +0x1134 samp::CVehicle* m_pObject[2000]     (8000 = 0x1F40)
// +0x3074 BOOL            m_bNotEmpty[2000]   (8000 = 0x1F40)
// +0x4FB4 ::CVehicle*     m_pGameObject[2000] (8000 = 0x1F40)
constexpr uintptr_t kVehPoolObjectsOffset     = 0x1134;
constexpr uintptr_t kVehPoolNotEmptyOffset    = 0x3074;
constexpr uintptr_t kVehPoolGameObjectsOffset = 0x4FB4;

// SA-MP CVehicle : public CEntity layout (packed, identical across R1/R3-1/R5/0.3.DL-R1):
// +0x00 vtable (4) + pad_4 (60) -> +0x40 m_pGameEntity (4), +0x44 m_handle (4),
// +0x48 m_pTrailer (4), +0x4C m_pGameVehicle (4)
constexpr uintptr_t kSampEntityGamePtrOffset  = 0x40;
constexpr uintptr_t kSampVehicleGamePtrOffset = 0x4C;
constexpr uint16_t  kSampMaxVehicles          = 2000;

bool IsValidPointer(const void* ptr) noexcept {
    const uintptr_t v = reinterpret_cast<uintptr_t>(ptr);
    return v >= 0x10000u && v < 0xFFF00000u;
}

bool SafeReadPtr(uintptr_t addr, void*& outPtr) noexcept {
    outPtr = nullptr;
    if (addr < 0x10000u) {
        return false;
    }
    __try {
        outPtr = *reinterpret_cast<void* const*>(addr);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        outPtr = nullptr;
        return false;
    }
}

bool SafeReadInt32(uintptr_t addr, int32_t& outVal) noexcept {
    outVal = 0;
    if (addr < 0x10000u) {
        return false;
    }
    __try {
        outVal = *reinterpret_cast<const int32_t*>(addr);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        outVal = 0;
        return false;
    }
}

} // namespace

bool SampCompat::Detect() {
    const HMODULE hSamp = GetModuleHandleA("samp.dll");
    if (!hSamp) {
        return false;
    }

    g_sampBase = reinterpret_cast<uintptr_t>(hSamp);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(g_sampBase);
    if (!dos || dos->e_magic != IMAGE_DOS_SIGNATURE) {
        g_sampBase = 0;
        return false;
    }
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(g_sampBase + dos->e_lfanew);
    if (!nt || nt->Signature != IMAGE_NT_SIGNATURE) {
        g_sampBase = 0;
        return false;
    }

    g_entryPoint = nt->OptionalHeader.AddressOfEntryPoint;
    g_offsets    = {};

    switch (g_entryPoint) {
    case 0x31DF13: // SA-MP 0.3.7-R1
        g_version = SampVersion::V037_R1;
        g_offsets = {
            .entryPoint            = 0x31DF13,
            .refNetGame            = 0x21A0F8,
            .rakClientOffset       = 0x3C9,
            .handleRpcPacket       = 0x372F0,
            .allocPacket           = 0x347E0,
            .offsetPackets         = 0xDB6,
            .writeLock             = 0x35B10,
            .writeUnlock           = 0x35B50,
            .refChat               = 0x21A0E4,
            .chatAddMessage        = 0x645A0,
            .netGamePoolsOffset    = 0x3CD,
            .poolsVehicleOffset    = 0x1C,
            .netGameGetVehiclePool = 0x1170,
            .netGameGetState       = 0x2E20,
            .vehPoolCreate         = 0x1B590,
            .vehPoolDelete         = 0x1AF90,
            .vehPoolGet            = 0x1110,
            .vehPoolDoesExist      = 0x1140,
            .gameStateConnected    = 14
        };
        break;

    case 0xCC4D0: // SA-MP 0.3.7-R3-1
        g_version = SampVersion::V037_R3_1;
        g_offsets = {
            .entryPoint            = 0xCC4D0,
            .refNetGame            = 0x26E8DC,
            .rakClientOffset       = 0x2C,
            .handleRpcPacket       = 0x3A6A0,
            .allocPacket           = 0x37B90,
            .offsetPackets         = 0xDB6,
            .writeLock             = 0x38EC0,
            .writeUnlock           = 0x38F00,
            .refChat               = 0x26E8C8,
            .chatAddMessage        = 0x679F0,
            .netGamePoolsOffset    = 0x3DE,
            .poolsVehicleOffset    = 0x0C,
            .netGameGetVehiclePool = 0x1170,
            .netGameGetState       = 0x2E10,
            .vehPoolCreate         = 0x1E930,
            .vehPoolDelete         = 0x1E330,
            .vehPoolGet            = 0x1110,
            .vehPoolDoesExist      = 0x1140,
            .gameStateConnected    = 5
        };
        break;

    case 0xCBCB0: // SA-MP 0.3.7-R4 (RakHook supported; pool hooks disabled unless matched)
        g_version = SampVersion::V037_R4;
        g_offsets = {
            .entryPoint            = 0xCBCB0,
            .refNetGame            = 0x26EA0C,
            .rakClientOffset       = 0x2C,
            .handleRpcPacket       = 0x3AD90,
            .allocPacket           = 0x38280,
            .offsetPackets         = 0xDB6,
            .writeLock             = 0x395B0,
            .writeUnlock           = 0x395F0,
            .refChat               = 0,
            .chatAddMessage        = 0,
            .netGamePoolsOffset    = 0,
            .poolsVehicleOffset    = 0,
            .netGameGetVehiclePool = 0,
            .netGameGetState       = 0,
            .vehPoolCreate         = 0,
            .vehPoolDelete         = 0,
            .vehPoolGet            = 0,
            .vehPoolDoesExist      = 0,
            .gameStateConnected    = 5
        };
        break;

    case 0xCBC90: // SA-MP 0.3.7-R5 / R5-1
        g_version = SampVersion::V037_R5;
        g_offsets = {
            .entryPoint            = 0xCBC90,
            .refNetGame            = 0x26EB94,
            .rakClientOffset       = 0x0,
            .handleRpcPacket       = 0x3ADE0,
            .allocPacket           = 0x382D0,
            .offsetPackets         = 0xDB6,
            .writeLock             = 0x39600,
            .writeUnlock           = 0x39640,
            .refChat               = 0x26EB80,
            .chatAddMessage        = 0x68170,
            .netGamePoolsOffset    = 0x3DE,
            .poolsVehicleOffset    = 0x00,
            .netGameGetVehiclePool = 0x1180,
            .netGameGetState       = 0x2E30,
            .vehPoolCreate         = 0x1F080,
            .vehPoolDelete         = 0x1EA80,
            .vehPoolGet            = 0x1120,
            .vehPoolDoesExist      = 0x1150,
            .gameStateConnected    = 5
        };
        break;

    case 0xFDB60: // SA-MP 0.3.DL-R1 (rakClientOffset = 0x2C, m_pPools = +0x3DE, m_pVehicle = +0x0C)
        g_version = SampVersion::V03DL_R1;
        g_offsets = {
            .entryPoint            = 0xFDB60,
            .refNetGame            = 0x2ACA24,
            .rakClientOffset       = 0x2C,
            .handleRpcPacket       = 0x3A8A0,
            .allocPacket           = 0x37D90,
            .offsetPackets         = 0xDB6,
            .writeLock             = 0x390C0,
            .writeUnlock           = 0x39100,
            .refChat               = 0x2ACA10,
            .chatAddMessage        = 0x67BE0,
            .netGamePoolsOffset    = 0x3DE,
            .poolsVehicleOffset    = 0x0C,
            .netGameGetVehiclePool = 0x1180,
            .netGameGetState       = 0x2E60,
            .vehPoolCreate         = 0x1EB40,
            .vehPoolDelete         = 0x1E540,
            .vehPoolGet            = 0x1120,
            .vehPoolDoesExist      = 0x1150,
            .gameStateConnected    = 5
        };
        break;

    default:
        g_version = SampVersion::Unknown;
        return false;
    }

    return true;
}

SampVersion SampCompat::GetVersion() noexcept {
    return g_version;
}

const char* SampCompat::GetVersionName() noexcept {
    switch (g_version) {
    case SampVersion::V037_R1:   return "SA-MP 0.3.7-R1";
    case SampVersion::V037_R3_1: return "SA-MP 0.3.7-R3-1";
    case SampVersion::V037_R4:   return "SA-MP 0.3.7-R4";
    case SampVersion::V037_R5:   return "SA-MP 0.3.7-R5";
    case SampVersion::V03DL_R1:  return "SA-MP 0.3.DL-R1";
    default:                     return "Unknown";
    }
}

uintptr_t SampCompat::GetBaseAddress() noexcept {
    return g_sampBase;
}

uint32_t SampCompat::GetEntryPoint() noexcept {
    return g_entryPoint;
}

const SampOffsets& SampCompat::GetOffsets() noexcept {
    return g_offsets;
}

bool SampCompat::HasFullPoolSupport() noexcept {
    return g_sampBase != 0 &&
           g_offsets.vehPoolCreate != 0 &&
           g_offsets.vehPoolDelete != 0 &&
           g_offsets.netGamePoolsOffset != 0;
}

int32_t SampCompat::GetGtaGameState() noexcept {
    return *reinterpret_cast<const volatile int32_t*>(kGtaGameStateAddr);
}

bool SampCompat::IsGtaGameReady() noexcept {
    return GetGtaGameState() == kGtaStatePlaying;
}

void* SampCompat::GetNetGame() noexcept {
    if (g_sampBase == 0 || g_offsets.refNetGame == 0) {
        return nullptr;
    }
    void* netGame = nullptr;
    if (!SafeReadPtr(g_sampBase + g_offsets.refNetGame, netGame)) {
        return nullptr;
    }
    return IsValidPointer(netGame) ? netGame : nullptr;
}

void* SampCompat::GetRakClient() noexcept {
    void* netGame = GetNetGame();
    if (!netGame) {
        return nullptr;
    }
    void* rakClient = nullptr;
    if (!SafeReadPtr(reinterpret_cast<uintptr_t>(netGame) + g_offsets.rakClientOffset, rakClient)) {
        return nullptr;
    }
    return IsValidPointer(rakClient) ? rakClient : nullptr;
}

bool SampCompat::IsRakClientReady() noexcept {
    if (!IsGtaGameReady()) {
        return false;
    }
    void* rakClient = GetRakClient();
    if (!rakClient) {
        return false;
    }
    void* vtableRaw = nullptr;
    if (!SafeReadPtr(reinterpret_cast<uintptr_t>(rakClient), vtableRaw) || !IsValidPointer(vtableRaw)) {
        return false;
    }
    auto** vtable = static_cast<void**>(vtableRaw);
    void* fn6 = nullptr;
    void* fn8 = nullptr;
    void* fn25 = nullptr;
    return SafeReadPtr(reinterpret_cast<uintptr_t>(&vtable[6]), fn6) && IsValidPointer(fn6) &&
           SafeReadPtr(reinterpret_cast<uintptr_t>(&vtable[8]), fn8) && IsValidPointer(fn8) &&
           SafeReadPtr(reinterpret_cast<uintptr_t>(&vtable[25]), fn25) && IsValidPointer(fn25);
}

void* SampCompat::GetVehiclePool() noexcept {
    if (!IsGtaGameReady()) {
        return nullptr;
    }
    void* netGame = GetNetGame();
    if (!netGame) {
        return nullptr;
    }

    // Primary: direct pointer chain CNetGame -> m_pPools -> m_pVehicle
    if (g_offsets.netGamePoolsOffset != 0) {
        void* pools = nullptr;
        if (SafeReadPtr(reinterpret_cast<uintptr_t>(netGame) + g_offsets.netGamePoolsOffset, pools) &&
            IsValidPointer(pools)) {
            void* vehPool = nullptr;
            if (SafeReadPtr(reinterpret_cast<uintptr_t>(pools) + g_offsets.poolsVehicleOffset, vehPool) &&
                IsValidPointer(vehPool)) {
                return vehPool;
            }
        }
    }

    // Fallback: CNetGame::GetVehiclePool()
    if (g_offsets.netGameGetVehiclePool != 0) {
        using GetVehPoolFn = void*(__thiscall*)(void*);
        auto fn            = reinterpret_cast<GetVehPoolFn>(g_sampBase + g_offsets.netGameGetVehiclePool);
        void* pool         = fn(netGame);
        return IsValidPointer(pool) ? pool : nullptr;
    }

    return nullptr;
}

bool SampCompat::IsConnectedToServer() noexcept {
    if (!IsGtaGameReady()) {
        return false;
    }
    void* netGame = GetNetGame();
    if (!netGame || g_offsets.netGameGetState == 0) {
        return false;
    }
    using GetStateFn = int(__thiscall*)(void*);
    auto fn          = reinterpret_cast<GetStateFn>(g_sampBase + g_offsets.netGameGetState);
    return fn(netGame) == g_offsets.gameStateConnected;
}

bool SampCompat::LookupVehicle(uint16_t vehicleId, SampVehicleLookup& out, void* knownVehPool) noexcept {
    out = {};
    if (!IsGtaGameReady() || vehicleId >= kSampMaxVehicles || !HasFullPoolSupport()) {
        return false;
    }

    void* vehPool = IsValidPointer(knownVehPool) ? knownVehPool : GetVehiclePool();
    out.vehPool   = vehPool;
    if (!IsValidPointer(vehPool)) {
        out.source = "null_vehPool";
        return false;
    }

    const uintptr_t poolBase  = reinterpret_cast<uintptr_t>(vehPool);
    const uintptr_t idxOffset = static_cast<uintptr_t>(vehicleId) * sizeof(void*);

    // Read packed CVehiclePool arrays directly (+0x3074 m_bNotEmpty, +0x1134 m_pObject, +0x4FB4 m_pGameObject).
    int32_t notEmptyVal = 0;
    if (SafeReadInt32(poolBase + kVehPoolNotEmptyOffset + idxOffset, notEmptyVal)) {
        out.notEmpty = (notEmptyVal != 0);
    }

    void* sampVeh = nullptr;
    if (SafeReadPtr(poolBase + kVehPoolObjectsOffset + idxOffset, sampVeh) && IsValidPointer(sampVeh)) {
        out.sampVeh = sampVeh;
    }

    void* gtaFromPool = nullptr;
    if (SafeReadPtr(poolBase + kVehPoolGameObjectsOffset + idxOffset, gtaFromPool) && IsValidPointer(gtaFromPool)) {
        out.gtaVeh = gtaFromPool;
        out.source = "pool.m_pGameObject";
        return true;
    }

    // Fallback 1: read ::CVehicle* from samp::CVehicle->m_pGameVehicle (+0x4C) or CEntity->m_pGameEntity (+0x40).
    if (IsValidPointer(out.sampVeh)) {
        const uintptr_t sampVehAddr = reinterpret_cast<uintptr_t>(out.sampVeh);
        void* gtaPtr = nullptr;
        if (SafeReadPtr(sampVehAddr + kSampVehicleGamePtrOffset, gtaPtr) && IsValidPointer(gtaPtr)) {
            out.gtaVeh = gtaPtr;
            out.source = "sampVeh.m_pGameVehicle(+0x4C)";
            return true;
        }
        if (SafeReadPtr(sampVehAddr + kSampEntityGamePtrOffset, gtaPtr) && IsValidPointer(gtaPtr)) {
            out.gtaVeh = gtaPtr;
            out.source = "sampVeh.m_pGameEntity(+0x40)";
            return true;
        }
    }

    // Fallback 2: native CVehiclePool::Get(vehicleId) getter if direct array didn't yield a pointer.
    if (!out.sampVeh && g_offsets.vehPoolDoesExist != 0 && g_offsets.vehPoolGet != 0) {
        using DoesExistFn = BOOL(__thiscall*)(void*, uint16_t);
        using GetVehFn    = void*(__thiscall*)(void*, uint16_t);
        auto doesExist    = reinterpret_cast<DoesExistFn>(g_sampBase + g_offsets.vehPoolDoesExist);
        if (doesExist(vehPool, vehicleId)) {
            out.notEmpty = true;
            auto getVeh  = reinterpret_cast<GetVehFn>(g_sampBase + g_offsets.vehPoolGet);
            void* sv     = getVeh(vehPool, vehicleId);
            if (IsValidPointer(sv)) {
                out.sampVeh = sv;
                void* gtaPtr = nullptr;
                if (SafeReadPtr(reinterpret_cast<uintptr_t>(sv) + kSampVehicleGamePtrOffset, gtaPtr) &&
                    IsValidPointer(gtaPtr)) {
                    out.gtaVeh = gtaPtr;
                    out.source = "Get(id)->m_pGameVehicle";
                    return true;
                }
            }
        }
    }

    out.source = out.notEmpty ? "notEmpty_but_null_gtaVeh" : "not_streamed_in";
    return false;
}

void* SampCompat::GetGtaVehicleById(uint16_t vehicleId) noexcept {
    SampVehicleLookup info{};
    return LookupVehicle(vehicleId, info) ? info.gtaVeh : nullptr;
}

void SampCompat::EnqueueChatMessage(uint32_t argbColor, const std::string& text) {
    std::lock_guard<std::mutex> lock(g_chatMutex);
    if (g_chatQueue.size() < 64) {
        g_chatQueue.push_back({argbColor, text});
    }
}

void SampCompat::FlushChatQueue() {
    if (!IsGtaGameReady() || g_sampBase == 0 || g_offsets.refChat == 0 || g_offsets.chatAddMessage == 0) {
        return;
    }

    void* chat = nullptr;
    if (!SafeReadPtr(g_sampBase + g_offsets.refChat, chat) || !IsValidPointer(chat)) {
        return;
    }

    std::deque<QueuedChatMsg> pending;
    {
        std::lock_guard<std::mutex> lock(g_chatMutex);
        pending.swap(g_chatQueue);
    }

    using AddMessageFn = void(__thiscall*)(void*, uint32_t, const char*);
    auto addMsg        = reinterpret_cast<AddMessageFn>(g_sampBase + g_offsets.chatAddMessage);

    for (const auto& item : pending) {
        addMsg(chat, item.color, item.text.c_str());
    }
}

void SampCompat::ClearChatQueue() {
    std::lock_guard<std::mutex> lock(g_chatMutex);
    g_chatQueue.clear();
}

} // namespace customveh
