/*
 * Project: CustomVehClient & CustomVehServer
 * Copyright (c) 2026 ScsRoy. All Rights Reserved.
 * Proprietary and Confidential. Unauthorized copying is strictly prohibited.
 */

#include "vehicle_loader.h"

#include "logger.h"
#include "samp_compat.h"

#include <MinHook.h>
#include <Windows.h>

#include <malloc.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace customveh {

namespace {

// ============================================================================
// GTA San Andreas 1.0 US verified engine layouts & addresses (plugin-sdk / gta-reversed)
// ============================================================================

constexpr uintptr_t kGtaModelInfoPtrsDefault   = 0xA9B0C8; // CModelInfo::ms_modelInfoPtrs[20000]
constexpr uintptr_t kGtaStreamingInfoDefault   = 0x8E4CC0; // CStreaming::ms_aInfoForModel[26316]
constexpr uintptr_t kGtaVehModelInfoVtable     = 0x85C5C8; // Native CVehicleModelInfo vtable (GTA SA 1.0 US)
constexpr uintptr_t kGtaCollisionCurrentModel  = 0x9689E0; // CCollisionPlugin::ms_currentModel
constexpr int32_t   kSafeMaxModelSlots         = 20000;    // Hard cap below vanilla CModelInfo/CStreaming limits
constexpr int32_t   kSafeMinScanSlot           = 1000;     // Never touch low IDs (peds, vehicles 400-611, weapons)
constexpr uint32_t  kRwStreamTypeFilename      = 2;        // rwSTREAMFILENAME
constexpr uint32_t  kRwStreamAccessRead        = 1;        // rwSTREAMREAD
constexpr uint32_t  kRwIdClump                 = 0x10;     // rwID_CLUMP
constexpr uint32_t  kMinVehStructHeadroom      = 4;        // Reserve slots in CVehicleStructure::m_pInfoPool

// CVehicle / CAutomobile field offsets (GTA SA 1.0 US, verified against plugin-sdk & gta_sa.exe)
constexpr uintptr_t kVehHandlingPtrOffset     = 0x384; // tHandlingData* m_pHandlingData
constexpr uintptr_t kVehPrimaryColorOffset    = 0x434; // uint8_t m_nPrimaryColor
constexpr uintptr_t kVehSecondaryColorOffset  = 0x435; // uint8_t m_nSecondaryColor
constexpr uintptr_t kVehTertiaryColorOffset   = 0x436; // uint8_t m_nTertiaryColor
constexpr uintptr_t kVehQuaternaryColorOffset = 0x437; // uint8_t m_nQuaternaryColor
constexpr uintptr_t kVehSubClassOffset        = 0x594; // eVehicleType m_nVehicleSubClass
constexpr uintptr_t kVehCarNodesOffset        = 0x648; // CAutomobile::m_aCarNodes[25] (verified in 0x6A0770)
constexpr size_t    kVehCarNodesCount         = 25;
constexpr size_t    kVehVtableSetupSuspIdx    = 48;    // CVehicle::vtable + 0xC0 -> CAutomobile::SetupSuspensionLines (0x6A65D0)

// CColModel / CColData verified offsets (from gta_sa.exe 0x6AAB90, 0x6AABC7, 0x6A65EF..0x6A6626)
constexpr uintptr_t kColModelDataOffset       = 0x2C;  // CColModel::m_pColData
constexpr uintptr_t kColDataNumLinesOffset    = 0x06;  // CColData::m_nNumLines (uint8_t)
constexpr uintptr_t kColDataLinesOffset       = 0x10;  // CColData::m_pLines (CColLine*)

// eCarNodes indices for CAutomobile::m_aCarNodes[25]
constexpr size_t kCarNodeChassis = 1;
constexpr size_t kCarNodeWheelRF = 2;
constexpr size_t kCarNodeWheelRB = 4;
constexpr size_t kCarNodeWheelLF = 5;
constexpr size_t kCarNodeWheelLB = 7;

#pragma pack(push, 1)
struct CStreamingInfoRaw {
    int16_t  nextIndex;     // +0x00
    int16_t  prevIndex;     // +0x02
    int16_t  nextIndexOnCd; // +0x04
    uint8_t  flags;         // +0x06 (0x02 = GAME_REQUIRED, 0x08 = KEEP_IN_MEMORY)
    uint8_t  imgId;         // +0x07
    uint32_t cdPosn;        // +0x08
    uint32_t cdSize;        // +0x0C
    uint8_t  loadState;     // +0x10 (0 = NOT_LOADED, 1 = LOADED)
    uint8_t  pad[3];        // +0x11
};
#pragma pack(pop)
static_assert(sizeof(CStreamingInfoRaw) == 0x14, "CStreamingInfoRaw size mismatch");

struct CPoolRaw {
    uint8_t* objects;         // +0x00
    uint8_t* byteMap;         // +0x04 (bit 7 == 1 means slot is empty)
    int32_t  size;            // +0x08
    int32_t  firstFree;       // +0x0C
    bool     ownsAllocations; // +0x10
    bool     isLocked;        // +0x11
    uint8_t  pad[2];          // +0x12
};
static_assert(sizeof(CPoolRaw) == 0x14, "CPoolRaw size mismatch");

// Exact byte-for-byte mirror of GTA SA 1.0 US CVehicleModelInfo (size 0x308).
struct CVehicleModelInfoRaw {
    void**   vtable;                    // +0x000
    uint32_t m_nKey;                    // +0x004
    uint16_t m_nRefCount;               // +0x008
    int16_t  m_nTxdIndex;               // +0x00A
    uint8_t  m_nAlpha;                  // +0x00C
    uint8_t  m_nNum2dEffects;           // +0x00D
    int16_t  m_n2dEffectIndex;          // +0x00E
    int16_t  m_nObjectInfoIndex;        // +0x010
    uint16_t m_nBaseFlags;              // +0x012
    void*    m_pColModel;               // +0x014
    float    m_fDrawDistance;           // +0x018
    void*    m_pRwClump;                // +0x01C
    int32_t  m_dwAnimFileIndex;         // +0x020 (CClumpModelInfo)
    void*    m_pPlateMaterial;          // +0x024
    char     m_szPlateText[8];          // +0x028
    char     field_30;                  // +0x030
    uint8_t  m_nPlateType;              // +0x031
    char     m_szGameName[8];           // +0x032
    char     pad_3A[2];                 // +0x03A
    int32_t  m_nVehicleType;            // +0x03C
    float    m_fWheelSizeFront;         // +0x040
    float    m_fWheelSizeRear;          // +0x044
    int16_t  m_nWheelModelIndex;        // +0x048
    uint16_t m_nHandlingId;             // +0x04A
    uint8_t  m_nNumDoors;               // +0x04C
    uint8_t  m_nVehicleClass;           // +0x04D
    uint8_t  m_nVehFlags;               // +0x04E
    uint8_t  m_nWheelUpgradeClass;      // +0x04F
    uint8_t  m_nTimesUsed;              // +0x050
    char     field_51;                  // +0x051
    uint16_t m_nFrq;                    // +0x052
    uint32_t m_nCompRules;              // +0x054
    float    m_fBikeSteerAngle;         // +0x058
    void*    m_pVehicleStruct;          // +0x05C
    char     field_60[464];             // +0x060
    void*    m_apDirtMaterials[32];     // +0x230
    uint8_t  m_anPrimaryColors[8];      // +0x2B0
    uint8_t  m_anSecondaryColors[8];    // +0x2B8
    uint8_t  m_anTertiaryColors[8];     // +0x2C0
    uint8_t  m_anQuaternaryColors[8];   // +0x2C8
    uint8_t  m_nNumColorVariations;     // +0x2D0
    uint8_t  m_nLastColorVariation;     // +0x2D1
    uint8_t  m_nCurrentPrimaryColor;    // +0x2D2
    uint8_t  m_nCurrentSecondaryColor;  // +0x2D3
    uint8_t  m_nCurrentTertiaryColor;   // +0x2D4
    uint8_t  m_nCurrentQuaternaryColor; // +0x2D5
    int16_t  m_anUpgrades[18];          // +0x2D6
    int16_t  m_anRemapTxds[4];          // +0x2FA
    char     pad_302[2];                // +0x302
    void*    m_pAnimBlock;              // +0x304
};

static_assert(offsetof(CVehicleModelInfoRaw, m_nTxdIndex) == 0x00A);
static_assert(offsetof(CVehicleModelInfoRaw, m_pColModel) == 0x014);
static_assert(offsetof(CVehicleModelInfoRaw, m_pRwClump) == 0x01C);
static_assert(offsetof(CVehicleModelInfoRaw, m_dwAnimFileIndex) == 0x020);
static_assert(offsetof(CVehicleModelInfoRaw, m_szGameName) == 0x032);
static_assert(offsetof(CVehicleModelInfoRaw, m_nVehicleType) == 0x03C);
static_assert(offsetof(CVehicleModelInfoRaw, m_nHandlingId) == 0x04A);
static_assert(offsetof(CVehicleModelInfoRaw, m_pVehicleStruct) == 0x05C);
static_assert(offsetof(CVehicleModelInfoRaw, m_anPrimaryColors) == 0x2B0);
static_assert(offsetof(CVehicleModelInfoRaw, m_anUpgrades) == 0x2D6);
static_assert(offsetof(CVehicleModelInfoRaw, m_anRemapTxds) == 0x2FA);
static_assert(offsetof(CVehicleModelInfoRaw, m_pAnimBlock) == 0x304);
static_assert(sizeof(CVehicleModelInfoRaw) == 0x308);

// Exact CEntity prefix offsets for ::CVehicle* (GTA SA 1.0 US)
struct CEntityRaw {
    void**   vtable;        // +0x00
    uint8_t  placeable[20]; // +0x04 (CPlaceable = 0x18 bytes total including vtable)
    void*    m_pRwObject;   // +0x18
    uint32_t m_nFlags;      // +0x1C (bit 7 = bIsVisible)
    uint16_t m_nRandomSeed; // +0x20
    int16_t  m_nModelIndex; // +0x22
};
static_assert(offsetof(CEntityRaw, m_pRwObject) == 0x18);
static_assert(offsetof(CEntityRaw, m_nFlags) == 0x1C);
static_assert(offsetof(CEntityRaw, m_nModelIndex) == 0x22);

inline bool IsValidEnginePtr(const void* p) noexcept {
    const uintptr_t v = reinterpret_cast<uintptr_t>(p);
    return v >= 0x10000u && v < 0xFFF00000u;
}

inline bool IsReadableRange(const void* ptr, size_t size) noexcept {
    if (!IsValidEnginePtr(ptr)) {
        return false;
    }
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(ptr, &mbi, sizeof(mbi)) == 0) {
        return false;
    }
    if (mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0) {
        return false;
    }
    const uintptr_t addr = reinterpret_cast<uintptr_t>(ptr);
    const uintptr_t end  = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    return (addr + size) <= end;
}

// Resolve CModelInfo::ms_modelInfoPtrs (prefers relocated table if limit adjuster patched 0x40CD67, else 0xA9B0C8)
inline void** GetModelInfoPtrs() noexcept {
    void** patched = *reinterpret_cast<void***>(0x40CD67);
    if (IsReadableRange(patched, sizeof(void*) * 612) && IsValidEnginePtr(patched[400])) {
        return patched;
    }
    void** def = reinterpret_cast<void**>(kGtaModelInfoPtrsDefault);
    return IsReadableRange(def, sizeof(void*) * 612) ? def : nullptr;
}

inline int32_t GetModelInfoCount() noexcept {
    const int32_t count = *reinterpret_cast<const int32_t*>(0x40CD58);
    return (count >= 612 && count <= 100000) ? count : kSafeMaxModelSlots;
}

// Resolve CStreaming::ms_aInfoForModel (canonical 0x8E4CC0 on GTA SA 1.0 US, supports valid FLA relocation at 0x408B25)
inline CStreamingInfoRaw* GetStreamingInfoArray() noexcept {
    auto* patched = *reinterpret_cast<CStreamingInfoRaw**>(0x408B25);
    if (patched == reinterpret_cast<CStreamingInfoRaw*>(kGtaStreamingInfoDefault) ||
        IsReadableRange(patched, sizeof(CStreamingInfoRaw) * kSafeMaxModelSlots)) {
        return patched;
    }
    auto* def = reinterpret_cast<CStreamingInfoRaw*>(kGtaStreamingInfoDefault);
    return IsReadableRange(def, sizeof(CStreamingInfoRaw) * kSafeMaxModelSlots) ? def : nullptr;
}

inline CPoolRaw* GetVehicleStructurePool() noexcept {
    auto* pool = *reinterpret_cast<CPoolRaw**>(0xB4E680);
    return IsValidEnginePtr(pool) ? pool : nullptr;
}

inline uint32_t CountFreePoolSlots(const CPoolRaw* pool) noexcept {
    if (!pool || !IsValidEnginePtr(pool->byteMap) || pool->size <= 0) {
        return 0;
    }
    uint32_t freeCount = 0;
    for (int32_t i = 0; i < pool->size; ++i) {
        if ((pool->byteMap[i] & 0x80u) != 0) {
            ++freeCount;
        }
    }
    return freeCount;
}

// Engine function bindings (GTA SA 1.0 US)
inline uint32_t GtaGetUppercaseKey(const char* str) noexcept {
    return reinterpret_cast<uint32_t(__cdecl*)(const char*)>(0x53CF30)(str);
}

inline int32_t GtaTxdFindSlot(const char* name) noexcept {
    return reinterpret_cast<int32_t(__cdecl*)(const char*)>(0x731850)(name);
}

inline int32_t GtaTxdAddSlot(const char* name) noexcept {
    return reinterpret_cast<int32_t(__cdecl*)(const char*)>(0x731C80)(name);
}

inline bool GtaTxdLoadFromStream(int32_t slot, void* rwStream) noexcept {
    return reinterpret_cast<bool(__cdecl*)(int32_t, void*)>(0x731DD0)(slot, rwStream);
}

inline void GtaTxdRemove(int32_t slot) noexcept {
    reinterpret_cast<void(__cdecl*)(int32_t)>(0x731E90)(slot);
}

inline void GtaTxdPushCurrent() noexcept {
    reinterpret_cast<void(__cdecl*)()>(0x7316A0)();
}

inline void GtaTxdPopCurrent() noexcept {
    reinterpret_cast<void(__cdecl*)()>(0x7316B0)();
}

inline void GtaTxdSetCurrent(int32_t slot) noexcept {
    reinterpret_cast<void(__cdecl*)(int32_t)>(0x7319C0)(slot);
}

inline void GtaTxdAddRef(int32_t slot) noexcept {
    reinterpret_cast<void*(__cdecl*)(int32_t)>(0x731A00)(slot);
}

inline void GtaTxdRemoveRef(int32_t slot) noexcept {
    reinterpret_cast<void(__cdecl*)(int32_t)>(0x731A30)(slot);
}

inline uint32_t GtaTxdGetNumRefs(int32_t slot) noexcept {
    return reinterpret_cast<uint32_t(__cdecl*)(int32_t)>(0x731AA0)(slot);
}

inline void* GtaRwStreamOpen(uint32_t type, uint32_t access, const void* data) noexcept {
    return reinterpret_cast<void*(__cdecl*)(uint32_t, uint32_t, const void*)>(0x7ECEF0)(type, access, data);
}

inline int32_t GtaRwStreamClose(void* stream, void* data) noexcept {
    return reinterpret_cast<int32_t(__cdecl*)(void*, void*)>(0x7ECE20)(stream, data);
}

inline int32_t GtaRwStreamFindChunk(void* stream, uint32_t chunkType, uint32_t* lenOut, uint32_t* verOut) noexcept {
    return reinterpret_cast<int32_t(__cdecl*)(void*, uint32_t, uint32_t*, uint32_t*)>(0x7ED2D0)(
        stream, chunkType, lenOut, verOut
    );
}

inline void* GtaRpClumpStreamRead(void* stream) noexcept {
    return reinterpret_cast<void*(__cdecl*)(void*)>(0x74B420)(stream);
}

inline int32_t GtaRpClumpDestroy(void* clump) noexcept {
    return reinterpret_cast<int32_t(__cdecl*)(void*)>(0x74A310)(clump);
}

inline void GtaCollisionPluginSetModelInfo(void* mi) noexcept {
    // Sets CCollisionPlugin::ms_currentModel (0x9689E0) via native 0x41B350 and verifies directly.
    reinterpret_cast<void(__cdecl*)(void*)>(0x41B350)(mi);
    *reinterpret_cast<void**>(kGtaCollisionCurrentModel) = mi;
}

inline void GtaUseCommonVehicleTxd() noexcept {
    reinterpret_cast<void(__cdecl*)()>(0x4C75A0)();
}

inline void GtaStopUsingCommonVehicleTxd() noexcept {
    reinterpret_cast<void(__cdecl*)()>(0x4C75C0)();
}

inline void GtaBaseModelSetColModel(void* mi, void* colModel, bool isOwned) noexcept {
    reinterpret_cast<void(__thiscall*)(void*, void*, bool)>(0x4C4BC0)(mi, colModel, isOwned);
}

inline void GtaBaseModelAddRef(void* mi) noexcept {
    reinterpret_cast<void(__thiscall*)(void*)>(0x4C4BA0)(mi);
}

inline void GtaBaseModelRemoveRef(void* mi) noexcept {
    reinterpret_cast<void(__thiscall*)(void*)>(0x4C4BB0)(mi);
}

inline void GtaVehicleModelSetClump(void* mi, void* clump) noexcept {
    reinterpret_cast<void(__thiscall*)(void*, void*)>(0x4C95C0)(mi, clump);
}

inline void GtaVehicleModelDeleteRwObject(void* mi) noexcept {
    reinterpret_cast<void(__thiscall*)(void*)>(0x4C9890)(mi);
}

inline void GtaBaseModelDeleteCollision(void* mi) noexcept {
    reinterpret_cast<void(__thiscall*)(void*)>(0x4C4C40)(mi);
}

inline void GtaStreamingRequestModel(int32_t modelId, int32_t flags) noexcept {
    reinterpret_cast<void(__cdecl*)(int32_t, int32_t)>(0x4087E0)(modelId, flags);
}

inline void GtaStreamingLoadAllRequested(bool priorityOnly) noexcept {
    reinterpret_cast<void(__cdecl*)(bool)>(0x40EA10)(priorityOnly);
}

inline void GtaEntityUpdateRwMatrix(void* entity) noexcept {
    reinterpret_cast<void(__thiscall*)(void*)>(0x446F90)(entity);
}

inline void GtaEntityUpdateRwFrame(void* entity) noexcept {
    reinterpret_cast<void(__thiscall*)(void*)>(0x532B00)(entity);
}

inline void GtaAutomobileSetupModelNodes(void* vehicle) noexcept {
    reinterpret_cast<void(__thiscall*)(void*)>(0x6A0770)(vehicle);
}

// Safe CVehicleModelInfo validator (SEH-protected, no C++ objects with destructors).
// CRITICAL: CBaseModelInfo::GetModelType() at vtable[4] (0x4C7650) returns a 1-byte uint8_t in AL
// (`mov al, 6; ret`), leaving the upper 24 bits of EAX undefined! Must cast to uint8_t, NEVER int32_t.
bool IsVehicleModelInfo(
    uint16_t baseModelId,
    const void* mi,
    uintptr_t* outVtable,
    int32_t* outModelType
) noexcept {
    *outVtable    = 0;
    *outModelType = -1;

    if (!IsValidEnginePtr(mi)) {
        return false;
    }

    __try {
        void* const* vt = *reinterpret_cast<void* const* const*>(mi);
        if (!IsValidEnginePtr(vt)) {
            return false;
        }
        *outVtable = reinterpret_cast<uintptr_t>(vt);

        void* fnGetType = vt[4];
        if (IsValidEnginePtr(fnGetType)) {
            const uint8_t modelType = reinterpret_cast<uint8_t(__thiscall*)(const void*)>(fnGetType)(mi);
            *outModelType = static_cast<int32_t>(modelType);
            if (modelType == 6 /* MODEL_INFO_VEHICLE */) {
                return true;
            }
        }

        // Fallback if another mod hooked vtable or GetModelType: accept native CVehicleModelInfo vtable
        // (0x85C5C8) or any valid non-null vtable in the vanilla vehicle range (400..611).
        if (*outVtable == kGtaVehModelInfoVtable) {
            return true;
        }
        if (baseModelId >= 400 && baseModelId <= 611) {
            return true;
        }
        return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

inline bool IsAutomobileDerivedSubClass(int32_t subClass) noexcept {
    // eVehicleType: 0=AUTOMOBILE, 1=MTRUCK, 2=QUAD, 3=HELI, 4=PLANE, 11=TRAILER all inherit CAutomobile.
    return subClass == 0 || subClass == 1 || subClass == 2 || subClass == 3 || subClass == 4 || subClass == 11;
}

inline void* GetColDataPtr(const void* colModel) noexcept {
    if (!IsValidEnginePtr(colModel)) {
        return nullptr;
    }
    void* colData = *reinterpret_cast<void* const*>(reinterpret_cast<const uint8_t*>(colModel) + kColModelDataOffset);
    return IsValidEnginePtr(colData) ? colData : nullptr;
}

inline bool HasValidColData(const void* colModel) noexcept {
    return GetColDataPtr(colModel) != nullptr;
}

inline void ReadColLinesInfo(const void* colModel, void** outColData, void** outLines, uint8_t* outNumLines) noexcept {
    *outColData  = nullptr;
    *outLines    = nullptr;
    *outNumLines = 0;
    void* colData = GetColDataPtr(colModel);
    if (!colData) {
        return;
    }
    *outColData = colData;
    const auto* cdBytes = reinterpret_cast<const uint8_t*>(colData);
    *outNumLines = cdBytes[kColDataNumLinesOffset];
    void* lines  = *reinterpret_cast<void* const*>(cdBytes + kColDataLinesOffset);
    *outLines    = IsValidEnginePtr(lines) ? lines : nullptr;
}

inline void EnsureModelLoaded(int32_t modelId, int32_t streamFlags) noexcept {
    if (modelId <= 0 || modelId >= kSafeMaxModelSlots) {
        return;
    }
    CStreamingInfoRaw* streamArr = GetStreamingInfoArray();
    if (streamArr && streamArr[modelId].loadState == 1) {
        return;
    }
    GtaStreamingRequestModel(modelId, streamFlags);
    GtaStreamingLoadAllRequested(false);
}

// Isolated SEH-protected TXD loader using explicit RwStreamOpen + CTxdStore::LoadTxd(slot, stream)
// (avoids the infinite do-while(!stream) loop inside CTxdStore::LoadTxd(slot, filename) 0x7320B0).
bool SafeLoadTxdStream(int32_t txdSlot, const char* txdPathAnsi, int* outStage) noexcept {
    *outStage    = 0;
    void* stream = nullptr;
    bool  loaded = false;

    __try {
        stream = GtaRwStreamOpen(kRwStreamTypeFilename, kRwStreamAccessRead, txdPathAnsi);
        if (!stream) {
            *outStage = 1; // RwStreamOpen failed
            return false;
        }
        loaded = GtaTxdLoadFromStream(txdSlot, stream);
        GtaRwStreamClose(stream, nullptr);
        stream = nullptr;
        if (!loaded) {
            *outStage = 2; // CTxdStore::LoadTxd(slot, stream) returned false
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *outStage = 99;
        if (stream) {
            GtaRwStreamClose(stream, nullptr);
        }
        loaded = false;
    }

    return loaded;
}

// Isolated SEH-protected RenderWare DFF read & SetClump helper (no C++ objects with destructors in frame).
bool SafeLoadDffIntoModelInfo(
    const char* dffPathAnsi,
    int32_t txdSlot,
    CVehicleModelInfoRaw* modelInfo,
    void** outClumpPtr,
    int* outFailureStage
) noexcept {
    *outFailureStage = 0;
    *outClumpPtr     = nullptr;
    void* stream     = nullptr;
    void* clump      = nullptr;
    bool  txdPushed  = false;
    bool  commonTxd  = false;
    bool  colBound   = false;
    bool  success    = false;

    __try {
        stream = GtaRwStreamOpen(kRwStreamTypeFilename, kRwStreamAccessRead, dffPathAnsi);
        if (!stream) {
            *outFailureStage = 1; // RwStreamOpen failed
            return false;
        }

        if (!GtaRwStreamFindChunk(stream, kRwIdClump, nullptr, nullptr)) {
            *outFailureStage = 2; // rwID_CLUMP not found
            GtaRwStreamClose(stream, nullptr);
            return false;
        }

        GtaTxdPushCurrent();
        txdPushed = true;
        GtaTxdSetCurrent(txdSlot);

        GtaCollisionPluginSetModelInfo(modelInfo);
        colBound = true;

        GtaUseCommonVehicleTxd();
        commonTxd = true;

        clump = GtaRpClumpStreamRead(stream);

        GtaStopUsingCommonVehicleTxd();
        commonTxd = false;

        GtaCollisionPluginSetModelInfo(nullptr);
        colBound = false;

        GtaTxdPopCurrent();
        txdPushed = false;

        GtaRwStreamClose(stream, nullptr);
        stream = nullptr;

        *outClumpPtr = clump;
        if (!clump) {
            *outFailureStage = 3; // RpClumpStreamRead failed
            return false;
        }

        GtaVehicleModelSetClump(modelInfo, clump);
        if (!modelInfo->m_pRwClump || !modelInfo->m_pVehicleStruct) {
            *outFailureStage = 4; // SetClump did not populate clump/vehicleStruct
            return false;
        }

        success = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *outFailureStage = 99; // SEH exception during DFF parse/SetClump
        if (commonTxd) {
            GtaStopUsingCommonVehicleTxd();
        }
        if (colBound) {
            GtaCollisionPluginSetModelInfo(nullptr);
        }
        if (txdPushed) {
            GtaTxdPopCurrent();
        }
        if (stream) {
            GtaRwStreamClose(stream, nullptr);
        }
        if (clump && !modelInfo->m_pRwClump) {
            GtaRpClumpDestroy(clump);
        }
        success = false;
    }

    return success;
}

struct SwapDiagResult {
    bool     ok               = false;
    bool     usedFallback     = false;
    bool     calledSetupSusp  = false;
    bool     sehTriggered     = false;
    int32_t  oldModelIndex    = -1;
    int32_t  vehSubClass      = -1;
    void*    rwObjBefore      = nullptr;
    void*    rwObjAfter       = nullptr;
    void*    colDataPtr       = nullptr;
    void*    colLinesPtr      = nullptr;
    uint8_t  colNumLines      = 0;
    uint32_t carNodesNonNull  = 0;
    bool     hasChassisNode   = false;
    uint32_t wheelNodesCount  = 0;
};

// Isolated SEH-protected live CVehicle model swap (main thread only).
void SafeSwapEntityModel(
    CEntityRaw* entity,
    int32_t targetModelId,
    CVehicleModelInfoRaw* targetMi,
    SwapDiagResult* diag
) noexcept {
    *diag = {};
    __try {
        if (!IsValidEnginePtr(entity) || !IsValidEnginePtr(entity->vtable) || !IsValidEnginePtr(targetMi)) {
            return;
        }
        if (!IsValidEnginePtr(entity->vtable[5]) ||
            !IsValidEnginePtr(entity->vtable[7]) ||
            !IsValidEnginePtr(entity->vtable[8])) {
            return;
        }

        auto* vehBytes      = reinterpret_cast<uint8_t*>(entity);
        diag->oldModelIndex = static_cast<int32_t>(entity->m_nModelIndex);
        diag->rwObjBefore   = entity->m_pRwObject;
        diag->vehSubClass   = *reinterpret_cast<const int32_t*>(vehBytes + kVehSubClassOffset);

        // Save vehicle colors & handling pointer so swapping never loses server colors or handling.
        const uint8_t savedCol1     = vehBytes[kVehPrimaryColorOffset];
        const uint8_t savedCol2     = vehBytes[kVehSecondaryColorOffset];
        const uint8_t savedCol3     = vehBytes[kVehTertiaryColorOffset];
        const uint8_t savedCol4     = vehBytes[kVehQuaternaryColorOffset];
        void* const   savedHandling = *reinterpret_cast<void**>(vehBytes + kVehHandlingPtrOffset);

        // Preserve visibility bit (CEntity::CreateRwObject skips creation if bIsVisible == 0).
        const bool wasVisible = (entity->m_nFlags & 0x80u) != 0;
        if (!wasVisible) {
            entity->m_nFlags |= 0x80u;
        }

        using DeleteRwObjFn   = void(__thiscall*)(void*);
        using CreateRwObjFn   = void(__thiscall*)(void*);
        using SetModelIndexFn = void(__thiscall*)(void*, uint32_t);
        using SetupSuspFn     = void(__thiscall*)(void*);

        auto deleteRwObj   = reinterpret_cast<DeleteRwObjFn>(entity->vtable[8]);
        auto createRwObj   = reinterpret_cast<CreateRwObjFn>(entity->vtable[7]);
        auto setModelIndex = reinterpret_cast<SetModelIndexFn>(entity->vtable[5]);

        // 1. Cleanly destroy existing RpClump & decrement old model refcount while m_nModelIndex is still oldModelIndex.
        if (entity->m_pRwObject) {
            deleteRwObj(entity);
        }

        // 2. Reset m_nModelIndex to -1 (0xFFFF) so SetModelIndex treats this as a fresh model bind.
        entity->m_nModelIndex = static_cast<int16_t>(-1);

        // 3. Call virtual SetModelIndex(targetSlot) -> dispatches to CAutomobile/CBike/CBoat/etc.::SetModelIndex.
        setModelIndex(entity, static_cast<uint32_t>(targetModelId));

        // 4. Fallback if virtual SetModelIndex did not create the RenderWare clump.
        if (!entity->m_pRwObject) {
            diag->usedFallback    = true;
            entity->m_nModelIndex = static_cast<int16_t>(targetModelId);
            createRwObj(entity);
        }

        // 5. Restore original colors & handling pointer BEFORE SetupSuspensionLines (0x6A65D0 reads m_pHandlingData!).
        vehBytes[kVehPrimaryColorOffset]    = savedCol1;
        vehBytes[kVehSecondaryColorOffset]  = savedCol2;
        vehBytes[kVehTertiaryColorOffset]   = savedCol3;
        vehBytes[kVehQuaternaryColorOffset] = savedCol4;
        if (IsValidEnginePtr(savedHandling)) {
            *reinterpret_cast<void**>(vehBytes + kVehHandlingPtrOffset) = savedHandling;
        }

        // Force CVehicleModelInfo::SetVehicleColour to re-apply saved colors onto the new clump materials on next Render.
        targetMi->m_nCurrentPrimaryColor    = 255;
        targetMi->m_nCurrentSecondaryColor  = 255;
        targetMi->m_nCurrentTertiaryColor   = 255;
        targetMi->m_nCurrentQuaternaryColor = 255;

        // 6. Rebuild CAutomobile hierarchy nodes (0x6A0770) and virtual SetupSuspensionLines (vtable[48] = 0x6A65D0).
        // CRITICAL: Fresh embedded DFF CColModels start with CColData->m_pLines == nullptr (m_nNumLines == 0);
        // calling SetupSuspensionLines allocates & populates m_pLines[4], preventing the 0x006AABE8 PreRender crash!
        if (entity->m_pRwObject) {
            if (IsAutomobileDerivedSubClass(diag->vehSubClass)) {
                GtaAutomobileSetupModelNodes(entity);
            }

            if (HasValidColData(targetMi->m_pColModel) && IsValidEnginePtr(entity->vtable[kVehVtableSetupSuspIdx])) {
                auto setupSusp = reinterpret_cast<SetupSuspFn>(entity->vtable[kVehVtableSetupSuspIdx]);
                setupSusp(entity);
                diag->calledSetupSusp = true;
            }
        }

        if (!wasVisible) {
            entity->m_nFlags &= ~0x80u;
        }

        // 7. Capture post-swap collision & CAutomobile::m_aCarNodes[25] telemetry for diagnostics.
        ReadColLinesInfo(targetMi->m_pColModel, &diag->colDataPtr, &diag->colLinesPtr, &diag->colNumLines);
        if (IsAutomobileDerivedSubClass(diag->vehSubClass)) {
            void* const* carNodes = reinterpret_cast<void* const*>(vehBytes + kVehCarNodesOffset);
            uint32_t nonNull = 0;
            for (size_t i = 0; i < kVehCarNodesCount; ++i) {
                if (IsValidEnginePtr(carNodes[i])) {
                    ++nonNull;
                }
            }
            diag->carNodesNonNull = nonNull;
            diag->hasChassisNode  = IsValidEnginePtr(carNodes[kCarNodeChassis]);
            uint32_t wheels = 0;
            if (IsValidEnginePtr(carNodes[kCarNodeWheelRF])) ++wheels;
            if (IsValidEnginePtr(carNodes[kCarNodeWheelRB])) ++wheels;
            if (IsValidEnginePtr(carNodes[kCarNodeWheelLF])) ++wheels;
            if (IsValidEnginePtr(carNodes[kCarNodeWheelLB])) ++wheels;
            diag->wheelNodesCount = wheels;
        }

        // 8. Sync RenderWare matrix & frame hierarchy immediately so new model renders in-place.
        diag->rwObjAfter = entity->m_pRwObject;
        if (entity->m_pRwObject) {
            GtaEntityUpdateRwMatrix(entity);
            GtaEntityUpdateRwFrame(entity);
            diag->ok = true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        diag->sehTriggered = true;
        diag->ok           = false;
    }
}

std::string PathToAnsi(const std::filesystem::path& p) {
    const std::wstring w = p.wstring();
    if (w.empty()) {
        return {};
    }
    const int needed = WideCharToMultiByte(CP_ACP, 0, w.data(), static_cast<int>(w.size()),
                                           nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return p.string();
    }
    std::string out(static_cast<size_t>(needed), '\0');
    WideCharToMultiByte(CP_ACP, 0, w.data(), static_cast<int>(w.size()),
                        out.data(), needed, nullptr, nullptr);
    return out;
}

} // namespace

VehicleLoader::~VehicleLoader() {
    RemoveHooks();
}

bool VehicleLoader::InstallHooks() {
    if (hooksInstalled_) {
        return true;
    }
    if (!SampCompat::IsGtaGameReady()) {
        Logger::Warn("VehicleLoader: deferring CVehiclePool hooks until gGameState == 9");
        return false;
    }
    if (!SampCompat::HasFullPoolSupport()) {
        Logger::Warn("VehicleLoader: CVehiclePool hooks unavailable for %s (EP=0x%X)",
                     SampCompat::GetVersionName(), SampCompat::GetEntryPoint());
        return false;
    }

    const uintptr_t base = SampCompat::GetBaseAddress();
    if (base == 0) {
        Logger::Error("VehicleLoader: samp.dll base address is null");
        return false;
    }

    instance_       = this;
    const auto& off = SampCompat::GetOffsets();

    targetCreateAddr_ = reinterpret_cast<void*>(base + off.vehPoolCreate);
    targetDeleteAddr_ = reinterpret_cast<void*>(base + off.vehPoolDelete);

    if (MH_CreateHook(targetCreateAddr_, reinterpret_cast<void*>(&HookedVehiclePoolCreate), &origVehPoolCreate_) != MH_OK) {
        Logger::Error("VehicleLoader: MH_CreateHook failed for CVehiclePool::Create at %p", targetCreateAddr_);
        return false;
    }
    if (MH_CreateHook(targetDeleteAddr_, reinterpret_cast<void*>(&HookedVehiclePoolDelete), &origVehPoolDelete_) != MH_OK) {
        Logger::Error("VehicleLoader: MH_CreateHook failed for CVehiclePool::Delete at %p", targetDeleteAddr_);
        MH_RemoveHook(targetCreateAddr_);
        targetCreateAddr_ = nullptr;
        return false;
    }

    if (MH_EnableHook(targetCreateAddr_) != MH_OK || MH_EnableHook(targetDeleteAddr_) != MH_OK) {
        Logger::Error("VehicleLoader: MH_EnableHook failed for CVehiclePool hooks");
        MH_RemoveHook(targetCreateAddr_);
        MH_RemoveHook(targetDeleteAddr_);
        targetCreateAddr_ = nullptr;
        targetDeleteAddr_ = nullptr;
        return false;
    }

    hooksInstalled_ = true;
    Logger::Info("VehicleLoader: hooked CVehiclePool::Create (%p) & Delete (%p) | modelInfoPtrs=%p, streamingInfo=%p",
                 targetCreateAddr_, targetDeleteAddr_,
                 static_cast<void*>(GetModelInfoPtrs()),
                 static_cast<void*>(GetStreamingInfoArray()));
    return true;
}

void VehicleLoader::RemoveHooks() {
    if (!hooksInstalled_) {
        return;
    }
    if (targetCreateAddr_) {
        MH_DisableHook(targetCreateAddr_);
        MH_RemoveHook(targetCreateAddr_);
        targetCreateAddr_ = nullptr;
    }
    if (targetDeleteAddr_) {
        MH_DisableHook(targetDeleteAddr_);
        MH_RemoveHook(targetDeleteAddr_);
        targetDeleteAddr_ = nullptr;
    }
    origVehPoolCreate_ = nullptr;
    origVehPoolDelete_ = nullptr;
    hooksInstalled_    = false;
    instance_          = nullptr;
    Logger::Info("VehicleLoader: CVehiclePool hooks removed");
}

int32_t VehicleLoader::FindFreeInternalSlot() const {
    void** ptrs = GetModelInfoPtrs();
    if (!ptrs) {
        return -1;
    }
    const int32_t limit = std::min<int32_t>(GetModelInfoCount(), kSafeMaxModelSlots);

    for (int32_t slot = limit - 1; slot >= kSafeMinScanSlot; --slot) {
        if (ptrs[slot] == nullptr && slotToCustomId_.find(slot) == slotToCustomId_.end()) {
            return slot;
        }
    }
    return -1;
}

uint16_t VehicleLoader::LoadBatch(const std::vector<ReadyModelAsset>& assets) {
    uint16_t loadedCount = 0;
    for (const auto& asset : assets) {
        if (!asset.ok) {
            Logger::Warn("VehicleLoader: skipping customModelId=%u (asset download/CRC failed)",
                         asset.def.customModelId);
            continue;
        }
        if (LoadCustomModel(asset)) {
            ++loadedCount;
        }
    }

    Logger::Info("VehicleLoader: batch load complete (%u/%zu models ready)", loadedCount, assets.size());
    ReapplyStreamedVehicles();
    return loadedCount;
}

bool VehicleLoader::LoadCustomModel(const ReadyModelAsset& asset) {
    if (!SampCompat::IsGtaGameReady()) {
        Logger::Warn("VehicleLoader: refusing LoadCustomModel while gGameState != 9");
        return false;
    }
    const uint16_t customId = asset.def.customModelId;
    const uint16_t baseId   = asset.def.baseModelId;

    if (customId == 0) {
        Logger::Error("VehicleLoader: invalid customModelId=0");
        return false;
    }
    if (baseId < 400 || baseId > 611) {
        Logger::Error("VehicleLoader: invalid baseModelId=%u for customModelId=%u (expected 400..611)",
                      baseId, customId);
        return false;
    }

    if (auto it = loadedModels_.find(customId); it != loadedModels_.end() && it->second.loaded) {
        Logger::Info("VehicleLoader: customModelId=%u already loaded in internalSlot=%d (txdSlot=%d, m_pRwClump=%p)",
                     customId, it->second.internalSlot, it->second.txdSlot,
                     it->second.modelInfo ? static_cast<CVehicleModelInfoRaw*>(it->second.modelInfo)->m_pRwClump : nullptr);
        return true;
    }

    void** modelPtrs = GetModelInfoPtrs();
    if (!modelPtrs) {
        Logger::Error("VehicleLoader: CModelInfo::ms_modelInfoPtrs is null");
        return false;
    }
    auto* baseInfo = reinterpret_cast<CVehicleModelInfoRaw*>(modelPtrs[baseId]);
    uintptr_t baseVtable  = 0;
    int32_t baseModelType = -1;
    const bool validBase  = IsVehicleModelInfo(baseId, baseInfo, &baseVtable, &baseModelType);
    Logger::Info(
        "VehicleLoader: validated baseModelId=%u (ptr=%p, vtable=0x%08X, modelType=%d) -> %s",
        baseId, static_cast<void*>(baseInfo), static_cast<uint32_t>(baseVtable), baseModelType,
        validBase ? "OK" : "INVALID"
    );
    if (!validBase) {
        Logger::Error(
            "VehicleLoader: baseModelId=%u is not a valid CVehicleModelInfo (ptr=%p, vtable=0x%08X, modelType=%d)",
            baseId, static_cast<void*>(baseInfo), static_cast<uint32_t>(baseVtable), baseModelType
        );
        return false;
    }
    if (baseModelType != 6) {
        Logger::Warn(
            "VehicleLoader: baseModelId=%u accepted via fallback despite modelType=%d (vtable=0x%08X)",
            baseId, baseModelType, static_cast<uint32_t>(baseVtable)
        );
    }

    // Check CVehicleStructure::m_pInfoPool capacity before SetClump to prevent pool exhaustion crash.
    const CPoolRaw* vehStructPool = GetVehicleStructurePool();
    const uint32_t freeStructs    = CountFreePoolSlots(vehStructPool);
    if (freeStructs <= kMinVehStructHeadroom) {
        Logger::Error("VehicleLoader: CVehicleStructure pool nearly full (free=%u) - refusing customModelId=%u",
                      freeStructs, customId);
        return false;
    }

    const int32_t internalSlot = FindFreeInternalSlot();
    if (internalSlot < 0) {
        Logger::Error("VehicleLoader: no free internal model slot (< %d) available for customModelId=%u",
                      kSafeMaxModelSlots, customId);
        return false;
    }

    // 1. Allocate & load TXD into CTxdStore via safe RwStreamOpen + CTxdStore::LoadTxd(slot, stream)
    char txdSlotName[32];
    std::snprintf(txdSlotName, sizeof(txdSlotName), "cv_txd_%u", customId);

    int32_t txdSlot = GtaTxdFindSlot(txdSlotName);
    if (txdSlot >= 0) {
        if (GtaTxdGetNumRefs(txdSlot) == 0) {
            GtaTxdRemove(txdSlot);
        }
    } else {
        txdSlot = GtaTxdAddSlot(txdSlotName);
    }
    if (txdSlot < 0) {
        Logger::Error("VehicleLoader: CTxdStore::AddTxdSlot failed for '%s'", txdSlotName);
        return false;
    }

    const std::string txdAnsi = PathToAnsi(asset.txdPath);
    int txdFailStage = 0;
    if (!SafeLoadTxdStream(txdSlot, txdAnsi.c_str(), &txdFailStage)) {
        Logger::Error("VehicleLoader: TXD load failed for customModelId=%u (txdSlot=%d, stage=%d, path='%s')",
                      customId, txdSlot, txdFailStage, txdAnsi.c_str());
        return false;
    }
    GtaTxdAddRef(txdSlot); // Keep TXD resident for the lifetime of this custom model

    // 2. Allocate 16-byte aligned heap buffer (size 0x308) to avoid overflowing vanilla 212-entry ms_vehicleModelInfoStore.
    auto* modelInfo = static_cast<CVehicleModelInfoRaw*>(_aligned_malloc(sizeof(CVehicleModelInfoRaw), 16));
    if (!modelInfo) {
        GtaTxdRemoveRef(txdSlot);
        Logger::Error("VehicleLoader: out of memory allocating CVehicleModelInfo for customModelId=%u", customId);
        return false;
    }

    // Full 0x308-byte clone of baseInfo (preserves vtable, m_fDrawDistance +0x18, vehicle type, handling, colors,
    // upgrades, anim block, wheel sizes, flags), then reset all per-instance / clump-owned fields.
    std::memcpy(modelInfo, baseInfo, sizeof(CVehicleModelInfoRaw));

    char modelKeyName[32];
    std::snprintf(modelKeyName, sizeof(modelKeyName), "cv_veh_%u", customId);
    modelInfo->m_nKey                    = GtaGetUppercaseKey(modelKeyName);
    modelInfo->m_nRefCount               = 0;                                                         // +0x008
    modelInfo->m_nTxdIndex               = static_cast<int16_t>(txdSlot);                             // +0x00A
    modelInfo->m_nBaseFlags              = static_cast<uint16_t>(modelInfo->m_nBaseFlags & ~0x00A0u); // +0x012 clear col-own/lod bits
    modelInfo->m_pColModel               = nullptr;                                                   // +0x014 filled by DFF col or borrowed base col
    modelInfo->m_pRwClump                = nullptr;                                                   // +0x01C CBaseModelInfo::m_pRwObject/m_pRwClump
    modelInfo->m_pPlateMaterial          = nullptr;                                                   // +0x024 rebuilt by SetClump -> SetCarCustomPlate
    modelInfo->m_nTimesUsed              = 0;                                                         // +0x050
    modelInfo->m_pVehicleStruct          = nullptr;                                                   // +0x05C allocated fresh by SetClump
    std::memset(modelInfo->m_apDirtMaterials, 0, sizeof(modelInfo->m_apDirtMaterials));               // +0x230 clear base clump material ptrs
    modelInfo->m_nCurrentPrimaryColor    = 255;                                                       // +0x2D2
    modelInfo->m_nCurrentSecondaryColor  = 255;                                                       // +0x2D3
    modelInfo->m_nCurrentTertiaryColor   = 255;                                                       // +0x2D4
    modelInfo->m_nCurrentQuaternaryColor = 255;                                                       // +0x2D5

    // 3. Load raw .dff via RenderWare stream pipeline & CVehicleModelInfo::SetClump
    const std::string dffAnsi = PathToAnsi(asset.dffPath);
    void* clumpPtr = nullptr;
    int failStage  = 0;
    if (!SafeLoadDffIntoModelInfo(dffAnsi.c_str(), txdSlot, modelInfo, &clumpPtr, &failStage)) {
        Logger::Error("VehicleLoader: DFF load failed for customModelId=%u (internalSlot=%d, txdSlot=%d, clumpPtr=%p, stage=%d, path='%s')",
                      customId, internalSlot, txdSlot, clumpPtr, failStage, dffAnsi.c_str());
        if (modelInfo->m_pRwClump || modelInfo->m_pVehicleStruct) {
            GtaVehicleModelDeleteRwObject(modelInfo);
        }
        if (modelInfo->m_pColModel) {
            GtaBaseModelDeleteCollision(modelInfo);
        }
        _aligned_free(modelInfo);
        GtaTxdRemoveRef(txdSlot);
        return false;
    }

    // 4. Ensure valid collision model WITH valid m_pColData (+0x2C):
    //    prefer embedded DFF collision if complete; else keep baseId loaded & borrow baseInfo->m_pColModel.
    if (modelInfo->m_pColModel && !HasValidColData(modelInfo->m_pColModel)) {
        Logger::Warn("VehicleLoader: customModelId=%u embedded DFF colModel=%p has null m_pColData; discarding & borrowing baseModelId=%u collision",
                     customId, modelInfo->m_pColModel, baseId);
        GtaBaseModelDeleteCollision(modelInfo);
        modelInfo->m_pColModel = nullptr;
    }

    bool borrowedBaseCol = false;
    if (!modelInfo->m_pColModel) {
        if (!HasValidColData(baseInfo->m_pColModel)) {
            GtaStreamingRequestModel(baseId, 0x0A /* GAME_REQUIRED | KEEP_IN_MEMORY */);
            GtaStreamingLoadAllRequested(false);
        }
        if (HasValidColData(baseInfo->m_pColModel)) {
            // Lock baseId so GTA streaming never unloads the borrowed CColModel, and mark non-owned to prevent double-free.
            GtaBaseModelAddRef(baseInfo);
            borrowedBaseCol = true;
            GtaBaseModelSetColModel(modelInfo, baseInfo->m_pColModel, false);
            modelInfo->m_nBaseFlags = static_cast<uint16_t>(modelInfo->m_nBaseFlags & ~0x00A0u);
        } else {
            GtaBaseModelSetColModel(modelInfo, reinterpret_cast<void*>(0x968A00), false); // CTempColModels::ms_colModelBBox
            modelInfo->m_nBaseFlags = static_cast<uint16_t>(modelInfo->m_nBaseFlags & ~0x00A0u);
        }
    }

    // Ensure inherited wheel model (if any) is resident in CStreaming before any vehicle spawns or swaps to this model.
    if (modelInfo->m_nWheelModelIndex > 0 && modelInfo->m_nWheelModelIndex < kSafeMaxModelSlots) {
        EnsureModelLoaded(modelInfo->m_nWheelModelIndex, 0x0A);
    }

    // 5. Publish into CModelInfo::ms_modelInfoPtrs[internalSlot] & lock CStreaming::ms_aInfoForModel[internalSlot] (0x8E4CC0)
    modelPtrs[internalSlot] = modelInfo;

    uint8_t finalLoadState = 0;
    uint8_t finalFlags     = 0;
    CStreamingInfoRaw* streamArr = GetStreamingInfoArray();
    if (streamArr) {
        CStreamingInfoRaw& si = streamArr[internalSlot];
        si.nextIndex     = -1;
        si.prevIndex     = -1;
        si.nextIndexOnCd = -1;
        si.flags        |= 0x0A; // GAME_REQUIRED (0x02) | KEEP_IN_MEMORY (0x08)
        si.imgId         = 0;
        si.cdPosn        = 0;
        si.cdSize        = 0;
        si.loadState     = 1;    // LOADSTATE_LOADED
        finalLoadState   = si.loadState;
        finalFlags       = si.flags;
    } else {
        Logger::Warn("VehicleLoader: CStreaming::ms_aInfoForModel array unresolved when locking slot=%d", internalSlot);
    }

    GtaBaseModelAddRef(modelInfo); // Keep model & TXD reference count >= 1

    LoadedCustomModel entry{};
    entry.customModelId   = customId;
    entry.baseModelId     = baseId;
    entry.internalSlot    = internalSlot;
    entry.txdSlot         = txdSlot;
    entry.modelInfo       = modelInfo;
    entry.clumpPtr        = clumpPtr;
    entry.borrowedBaseCol = borrowedBaseCol;
    entry.loaded          = true;

    loadedModels_[customId]       = entry;
    slotToCustomId_[internalSlot] = customId;

    void*   colDataPtr  = nullptr;
    void*   colLinesPtr = nullptr;
    uint8_t colNumLines = 0;
    ReadColLinesInfo(modelInfo->m_pColModel, &colDataPtr, &colLinesPtr, &colNumLines);

    Logger::Info(
        "VehicleLoader: LOADED customModelId=%u (base=%u, vtable=0x%08X, modelType=%d, vehType=%d, wheelModel=%d) | "
        "internalSlot=%d | txdSlot=%d | clumpPtr=%p | m_pRwClump=%p | colModelPtr=%p (borrowed=%d, colData=%p, colLines=%p, numLines=%u) | "
        "vehicleStructPtr=%p | streamingArr=%p | streamingLoadState=%u | streamingFlags=0x%02X | dff='%s' txd='%s'",
        customId, baseId, static_cast<uint32_t>(baseVtable), baseModelType, modelInfo->m_nVehicleType,
        static_cast<int>(modelInfo->m_nWheelModelIndex),
        internalSlot, txdSlot, clumpPtr, modelInfo->m_pRwClump, modelInfo->m_pColModel,
        borrowedBaseCol ? 1 : 0, colDataPtr, colLinesPtr, static_cast<unsigned>(colNumLines),
        modelInfo->m_pVehicleStruct,
        static_cast<void*>(streamArr), static_cast<unsigned>(finalLoadState), static_cast<unsigned>(finalFlags),
        asset.def.dffName.c_str(), asset.def.txdName.c_str()
    );
    return true;
}

bool VehicleLoader::SwapGtaVehicleModel(
    void* gtaVehicle,
    int32_t targetModelId,
    uint16_t vehicleIdForLog,
    void* sampVehForLog,
    const char* lookupSource
) {
    if (!SampCompat::IsGtaGameReady()) {
        Logger::Warn("VehicleLoader: SWAP SKIP vehicleId=%u -> targetSlot=%d (reason=gGameState!=9)",
                     vehicleIdForLog, targetModelId);
        return false;
    }
    if (!IsValidEnginePtr(gtaVehicle)) {
        Logger::Warn("VehicleLoader: SWAP SKIP vehicleId=%u -> targetSlot=%d (reason=invalid_gtaVehPtr, sampVeh=%p, src=%s)",
                     vehicleIdForLog, targetModelId, sampVehForLog, lookupSource ? lookupSource : "none");
        return false;
    }
    if (targetModelId < 0 || targetModelId >= kSafeMaxModelSlots) {
        Logger::Warn("VehicleLoader: SWAP SKIP vehicleId=%u (reason=targetSlot_out_of_range:%d)",
                     vehicleIdForLog, targetModelId);
        return false;
    }

    auto* entity = static_cast<CEntityRaw*>(gtaVehicle);
    if (entity->m_nModelIndex == targetModelId) {
        Logger::Info("VehicleLoader: SWAP NOOP vehicleId=%u | sampVeh=%p | gtaVeh=%p | already at targetSlot=%d | rwObj=%p",
                     vehicleIdForLog, sampVehForLog, gtaVehicle, targetModelId, entity->m_pRwObject);
        return true;
    }

    void** modelPtrs = GetModelInfoPtrs();
    if (!modelPtrs) {
        Logger::Error("VehicleLoader: SWAP SKIP vehicleId=%u -> targetSlot=%d (reason=null_ms_modelInfoPtrs)",
                      vehicleIdForLog, targetModelId);
        return false;
    }
    auto* targetMi = reinterpret_cast<CVehicleModelInfoRaw*>(modelPtrs[targetModelId]);
    if (!IsValidEnginePtr(targetMi) || !targetMi->m_pRwClump || !targetMi->m_pVehicleStruct) {
        // If reverting to a vanilla vehicle (400..611) whose model was streamed out, reload it first.
        if (targetModelId >= 400 && targetModelId <= 611) {
            GtaStreamingRequestModel(targetModelId, 0);
            GtaStreamingLoadAllRequested(false);
            targetMi = reinterpret_cast<CVehicleModelInfoRaw*>(modelPtrs[targetModelId]);
        }
        if (!IsValidEnginePtr(targetMi) || !targetMi->m_pRwClump || !targetMi->m_pVehicleStruct) {
            Logger::Warn("VehicleLoader: SWAP SKIP vehicleId=%u -> targetSlot=%d (reason=target_clump_not_resident, mi=%p, clump=%p, vehStruct=%p)",
                         vehicleIdForLog, targetModelId,
                         static_cast<void*>(targetMi),
                         IsValidEnginePtr(targetMi) ? targetMi->m_pRwClump : nullptr,
                         IsValidEnginePtr(targetMi) ? targetMi->m_pVehicleStruct : nullptr);
            return false;
        }
    }

    if (!HasValidColData(targetMi->m_pColModel)) {
        Logger::Error("VehicleLoader: SWAP SKIP vehicleId=%u -> targetSlot=%d (reason=target_colData_null, colModel=%p)",
                      vehicleIdForLog, targetModelId, targetMi->m_pColModel);
        return false;
    }

    // Ensure wheel model is loaded in CStreaming before CreateInstance/SetupModelNodes runs.
    if (targetMi->m_nWheelModelIndex > 0 && targetMi->m_nWheelModelIndex < kSafeMaxModelSlots) {
        EnsureModelLoaded(targetMi->m_nWheelModelIndex, 0x0A);
    }

    // Verify vehicle subclass type matches before swapping (prevents CAutomobile vs CBike/CBoat node mismatch).
    if (entity->m_nModelIndex >= 0 && entity->m_nModelIndex < kSafeMaxModelSlots) {
        auto* currentMi = reinterpret_cast<CVehicleModelInfoRaw*>(modelPtrs[entity->m_nModelIndex]);
        if (IsValidEnginePtr(currentMi) && currentMi->m_nVehicleType != targetMi->m_nVehicleType) {
            Logger::Error("VehicleLoader: SWAP SKIP vehicleId=%u -> targetSlot=%d (reason=vehicleType_mismatch, current=%d vs target=%d)",
                          vehicleIdForLog, targetModelId, currentMi->m_nVehicleType, targetMi->m_nVehicleType);
            return false;
        }
    }

    SwapDiagResult diag{};
    SafeSwapEntityModel(entity, targetModelId, targetMi, &diag);

    if (diag.ok) {
        Logger::Info(
            "VehicleLoader: SWAP OK vehicleId=%u | src=%s | sampVeh=%p | gtaVeh=%p | oldModelIndex=%d -> targetSlot=%d | "
            "rwObjBefore=%p -> rwObjAfter=%p | subClass=%d | fallback=%d | setupSusp=%d | "
            "colData=%p | colLines=%p (numLines=%u) | carNodes=%u/25 (chassis=%d, wheels=%u/4)",
            vehicleIdForLog, lookupSource ? lookupSource : "unknown", sampVehForLog, gtaVehicle,
            diag.oldModelIndex, targetModelId, diag.rwObjBefore, diag.rwObjAfter,
            diag.vehSubClass, diag.usedFallback ? 1 : 0, diag.calledSetupSusp ? 1 : 0,
            diag.colDataPtr, diag.colLinesPtr, static_cast<unsigned>(diag.colNumLines),
            diag.carNodesNonNull, diag.hasChassisNode ? 1 : 0, diag.wheelNodesCount
        );
    } else {
        Logger::Error(
            "VehicleLoader: SWAP FAILED vehicleId=%u | src=%s | sampVeh=%p | gtaVeh=%p | oldModelIndex=%d -> targetSlot=%d | "
            "rwObjBefore=%p -> rwObjAfter=%p | subClass=%d | fallback=%d | setupSusp=%d | seh=%d | "
            "colData=%p | colLines=%p (numLines=%u) | carNodes=%u/25 (chassis=%d, wheels=%u/4)",
            vehicleIdForLog, lookupSource ? lookupSource : "unknown", sampVehForLog, gtaVehicle,
            diag.oldModelIndex, targetModelId, diag.rwObjBefore, diag.rwObjAfter,
            diag.vehSubClass, diag.usedFallback ? 1 : 0, diag.calledSetupSusp ? 1 : 0, diag.sehTriggered ? 1 : 0,
            diag.colDataPtr, diag.colLinesPtr, static_cast<unsigned>(diag.colNumLines),
            diag.carNodesNonNull, diag.hasChassisNode ? 1 : 0, diag.wheelNodesCount
        );
    }
    return diag.ok;
}

void VehicleLoader::QueueVehicleCustomModel(uint16_t vehicleId, uint16_t customModelId) {
    std::lock_guard<std::mutex> lock(pendingMutex_);
    pendingSwaps_.push_back({vehicleId, customModelId});
}

void VehicleLoader::ProcessPendingSwaps() {
    if (!SampCompat::IsGtaGameReady()) {
        return;
    }

    std::deque<PendingVehicleSwap> batch;
    {
        std::lock_guard<std::mutex> lock(pendingMutex_);
        if (pendingSwaps_.empty()) {
            return;
        }
        batch.swap(pendingSwaps_);
    }

    for (const auto& item : batch) {
        SetVehicleCustomModel(item.vehicleId, item.customModelId, nullptr);
    }
}

void VehicleLoader::SetVehicleCustomModel(uint16_t vehicleId, uint16_t customModelId, void* knownVehPool) {
    SampVehicleLookup lookup{};
    const bool foundVeh = SampCompat::LookupVehicle(vehicleId, lookup, knownVehPool);

    if (customModelId == 0) {
        vehicleAssignments_.erase(vehicleId);
        if (!foundVeh) {
            Logger::Info("VehicleLoader: cleared custom model for vehicleId=%u (not streamed: vehPool=%p, sampVeh=%p, notEmpty=%d, src=%s)",
                         vehicleId, lookup.vehPool, lookup.sampVeh, lookup.notEmpty ? 1 : 0, lookup.source);
            return;
        }

        int32_t revertTarget = -1;
        if (auto baseIt = vehicleBaseModels_.find(vehicleId); baseIt != vehicleBaseModels_.end()) {
            revertTarget = baseIt->second;
        } else {
            const int16_t curSlot = static_cast<CEntityRaw*>(lookup.gtaVeh)->m_nModelIndex;
            if (auto slotIt = slotToCustomId_.find(curSlot); slotIt != slotToCustomId_.end()) {
                if (auto modIt = loadedModels_.find(slotIt->second); modIt != loadedModels_.end()) {
                    revertTarget = modIt->second.baseModelId;
                }
            }
        }

        if (revertTarget >= 400 && revertTarget <= 611) {
            SwapGtaVehicleModel(lookup.gtaVeh, revertTarget, vehicleId, lookup.sampVeh, lookup.source);
        } else {
            Logger::Info("VehicleLoader: cleared custom model for vehicleId=%u (already vanilla model=%d)",
                         vehicleId, static_cast<int>(static_cast<CEntityRaw*>(lookup.gtaVeh)->m_nModelIndex));
        }
        return;
    }

    vehicleAssignments_[vehicleId] = customModelId;

    if (!foundVeh) {
        Logger::Info("VehicleLoader: queued vehicleId=%u -> customModelId=%u (not currently streamed: vehPool=%p, sampVeh=%p, notEmpty=%d, src=%s)",
                     vehicleId, customModelId, lookup.vehPool, lookup.sampVeh, lookup.notEmpty ? 1 : 0, lookup.source);
        return;
    }

    // Record vanilla base model if not yet captured (e.g. vehicle streamed in before hook or before assignment).
    const int16_t currentSlot = static_cast<CEntityRaw*>(lookup.gtaVeh)->m_nModelIndex;
    if (vehicleBaseModels_.find(vehicleId) == vehicleBaseModels_.end() &&
        currentSlot >= 400 && currentSlot <= 611) {
        vehicleBaseModels_[vehicleId] = currentSlot;
    }

    auto it = loadedModels_.find(customModelId);
    if (it == loadedModels_.end() || !it->second.loaded) {
        Logger::Info("VehicleLoader: deferred vehicleId=%u -> customModelId=%u (model not loaded yet; sampVeh=%p, gtaVeh=%p, curModel=%d)",
                     vehicleId, customModelId, lookup.sampVeh, lookup.gtaVeh, static_cast<int>(currentSlot));
        return;
    }

    SwapGtaVehicleModel(lookup.gtaVeh, it->second.internalSlot, vehicleId, lookup.sampVeh, lookup.source);
}

void VehicleLoader::ReapplyStreamedVehicles() {
    if (vehicleAssignments_.empty()) {
        return;
    }
    uint32_t swappedCount = 0;
    for (const auto& [vehicleId, customId] : vehicleAssignments_) {
        auto modIt = loadedModels_.find(customId);
        if (modIt == loadedModels_.end() || !modIt->second.loaded) {
            continue;
        }
        SampVehicleLookup lookup{};
        if (!SampCompat::LookupVehicle(vehicleId, lookup)) {
            Logger::Info("VehicleLoader: reapply vehicleId=%u -> customModelId=%u skipped (not streamed: src=%s)",
                         vehicleId, customId, lookup.source);
            continue;
        }
        const int16_t curSlot = static_cast<CEntityRaw*>(lookup.gtaVeh)->m_nModelIndex;
        if (vehicleBaseModels_.find(vehicleId) == vehicleBaseModels_.end() &&
            curSlot >= 400 && curSlot <= 611) {
            vehicleBaseModels_[vehicleId] = curSlot;
        }
        if (curSlot != modIt->second.internalSlot) {
            if (SwapGtaVehicleModel(lookup.gtaVeh, modIt->second.internalSlot, vehicleId, lookup.sampVeh, lookup.source)) {
                ++swappedCount;
            }
        }
    }
    Logger::Info("VehicleLoader: ReapplyStreamedVehicles complete (assignments=%zu, swapped=%u)",
                 vehicleAssignments_.size(), swappedCount);
}

void VehicleLoader::UnloadSingleModel(LoadedCustomModel& entry) {
    if (entry.internalSlot >= 0 && entry.internalSlot < kSafeMaxModelSlots) {
        if (void** modelPtrs = GetModelInfoPtrs()) {
            if (modelPtrs[entry.internalSlot] == entry.modelInfo) {
                modelPtrs[entry.internalSlot] = nullptr;
            }
        }
        if (auto* streamArr = GetStreamingInfoArray()) {
            streamArr[entry.internalSlot].loadState = 0; // LOADSTATE_NOT_LOADED
            streamArr[entry.internalSlot].flags     = 0;
        }
    }

    if (entry.borrowedBaseCol && entry.baseModelId >= 400 && entry.baseModelId <= 611) {
        if (void** modelPtrs = GetModelInfoPtrs()) {
            if (IsValidEnginePtr(modelPtrs[entry.baseModelId])) {
                GtaBaseModelRemoveRef(modelPtrs[entry.baseModelId]);
            }
        }
        entry.borrowedBaseCol = false;
    }

    if (entry.modelInfo) {
        auto* mi = static_cast<CVehicleModelInfoRaw*>(entry.modelInfo);
        if (mi->m_nRefCount > 0) {
            GtaBaseModelRemoveRef(mi);
        }
        if (mi->m_pRwClump || mi->m_pVehicleStruct) {
            GtaVehicleModelDeleteRwObject(mi);
        }
        if (mi->m_pColModel) {
            GtaBaseModelDeleteCollision(mi);
        }
        _aligned_free(mi);
        entry.modelInfo = nullptr;
    }

    if (entry.txdSlot >= 0) {
        GtaTxdRemoveRef(entry.txdSlot);
        entry.txdSlot = -1;
    }

    entry.clumpPtr = nullptr;
    entry.loaded   = false;
}

void VehicleLoader::ResetAll(bool restoreStreamedVehicles) {
    {
        std::lock_guard<std::mutex> lock(pendingMutex_);
        pendingSwaps_.clear();
    }

    if (restoreStreamedVehicles && !loadedModels_.empty()) {
        for (uint16_t vehId = 0; vehId < 2000; ++vehId) {
            SampVehicleLookup lookup{};
            if (!SampCompat::LookupVehicle(vehId, lookup)) {
                continue;
            }
            const int16_t curSlot = static_cast<CEntityRaw*>(lookup.gtaVeh)->m_nModelIndex;
            auto slotIt = slotToCustomId_.find(curSlot);
            if (slotIt != slotToCustomId_.end()) {
                int32_t revertModel = -1;
                if (auto baseIt = vehicleBaseModels_.find(vehId); baseIt != vehicleBaseModels_.end()) {
                    revertModel = baseIt->second;
                } else if (auto modIt = loadedModels_.find(slotIt->second); modIt != loadedModels_.end()) {
                    revertModel = modIt->second.baseModelId;
                }
                if (revertModel >= 400 && revertModel <= 611) {
                    SwapGtaVehicleModel(lookup.gtaVeh, revertModel, vehId, lookup.sampVeh, lookup.source);
                }
            }
        }
    }

    for (auto& [customId, entry] : loadedModels_) {
        UnloadSingleModel(entry);
    }

    loadedModels_.clear();
    slotToCustomId_.clear();
    vehicleAssignments_.clear();
    vehicleBaseModels_.clear();

    Logger::Info("VehicleLoader: reset all custom models & vehicle assignments");
}

void VehicleLoader::OnVehicleStreamedIn(void* pool, uint16_t vehicleId, int32_t baseModelId) {
    vehicleBaseModels_[vehicleId] = baseModelId;

    auto assignIt = vehicleAssignments_.find(vehicleId);
    if (assignIt == vehicleAssignments_.end()) {
        return;
    }

    auto modIt = loadedModels_.find(assignIt->second);
    if (modIt == loadedModels_.end() || !modIt->second.loaded) {
        Logger::Info("VehicleLoader: stream-in vehicleId=%u (base=%d) has customModelId=%u pending load",
                     vehicleId, baseModelId, assignIt->second);
        return;
    }

    SampVehicleLookup lookup{};
    if (SampCompat::LookupVehicle(vehicleId, lookup, pool)) {
        SwapGtaVehicleModel(lookup.gtaVeh, modIt->second.internalSlot, vehicleId, lookup.sampVeh, lookup.source);
    } else {
        Logger::Warn("VehicleLoader: post-create lookup failed for vehicleId=%u (pool=%p, sampVeh=%p, notEmpty=%d, src=%s)",
                     vehicleId, lookup.vehPool, lookup.sampVeh, lookup.notEmpty ? 1 : 0, lookup.source);
    }
}

void VehicleLoader::OnVehicleStreamedOut(uint16_t vehicleId) {
    vehicleBaseModels_.erase(vehicleId);
}

int __fastcall VehicleLoader::HookedVehiclePoolCreate(void* pool, void* /*edx*/, void* pVehicleInfo) {
    using OrigCreateFn = int(__thiscall*)(void*, void*);
    auto* self = instance_;
    if (!self || !self->origVehPoolCreate_ || !IsValidEnginePtr(pool)) {
        return 0;
    }

    // NEVER substitute internalSlot (19xxx) before orig Create: samp.dll validates 400..611.
    const int result = reinterpret_cast<OrigCreateFn>(self->origVehPoolCreate_)(pool, pVehicleInfo);
    if (result && IsValidEnginePtr(pVehicleInfo) && SampCompat::IsGtaGameReady()) {
        const auto* info = static_cast<const SampVehicleInfo*>(pVehicleInfo);
        self->OnVehicleStreamedIn(pool, info->id, info->modelId);
    }
    return result;
}

int __fastcall VehicleLoader::HookedVehiclePoolDelete(void* pool, void* /*edx*/, uint16_t vehicleId) {
    using OrigDeleteFn = int(__thiscall*)(void*, uint16_t);
    auto* self = instance_;
    if (!self || !self->origVehPoolDelete_ || !IsValidEnginePtr(pool)) {
        return 0;
    }

    const int result = reinterpret_cast<OrigDeleteFn>(self->origVehPoolDelete_)(pool, vehicleId);
    self->OnVehicleStreamedOut(vehicleId);
    return result;
}

} // namespace customveh
