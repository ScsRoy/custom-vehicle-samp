/*
 * Project: CustomVehClient & CustomVehServer
 * Copyright (c) 2026 ScsRoy. All Rights Reserved.
 * Proprietary and Confidential. Unauthorized copying is strictly prohibited.
 */

#pragma once

#include "downloader.h"

#include <cstdint>
#include <deque>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace customveh {

struct LoadedCustomModel {
    uint16_t customModelId  = 0;
    uint16_t baseModelId    = 0;
    int32_t  internalSlot   = -1;
    int32_t  txdSlot         = -1;
    void*    modelInfo       = nullptr; // 16-byte aligned heap-allocated CVehicleModelInfoRaw (size 0x308)
    void*    clumpPtr        = nullptr;
    bool     borrowedBaseCol = false;
    bool     loaded         = false;
};

struct PendingVehicleSwap {
    uint16_t vehicleId     = 0;
    uint16_t customModelId = 0; // 0 = restore base/default model
};

class VehicleLoader {
public:
    VehicleLoader() = default;
    ~VehicleLoader();

    VehicleLoader(const VehicleLoader&) = delete;
    VehicleLoader& operator=(const VehicleLoader&) = delete;

    // Installs SA-MP CVehiclePool::Create / Delete hooks. Requires MinHook initialized first.
    bool InstallHooks();
    void RemoveHooks();

    // Must be called strictly on the GTA SA main game thread!
    uint16_t LoadBatch(const std::vector<ReadyModelAsset>& assets);
    bool     LoadCustomModel(const ReadyModelAsset& asset);

    // Thread-safe enqueue of PKT_VEH_SET_MODEL requests to be applied strictly on main game thread.
    void QueueVehicleCustomModel(uint16_t vehicleId, uint16_t customModelId);

    // Drains queued swap requests and ensures already-streamed vehicles are updated on main thread.
    void ProcessPendingSwaps();

    // Applies customModelId to vehicleId immediately on the main game thread.
    void SetVehicleCustomModel(uint16_t vehicleId, uint16_t customModelId, void* knownVehPool = nullptr);

    // Re-applies assignments for any currently streamed vehicles (e.g. after batch load completes).
    void ReapplyStreamedVehicles();

    // Safely reverts all streamed vehicles back to base models and unloads all custom model slots.
    // Must be called on the main game thread (or during shutdown).
    void ResetAll(bool restoreStreamedVehicles = true);

    [[nodiscard]] size_t GetLoadedModelCount() const noexcept {
        return loadedModels_.size();
    }

private:
    int32_t FindFreeInternalSlot() const;
    bool    SwapGtaVehicleModel(
        void* gtaVehicle,
        int32_t targetModelId,
        uint16_t vehicleIdForLog,
        void* sampVehForLog,
        const char* lookupSource
    );
    void    UnloadSingleModel(LoadedCustomModel& entry);

    static int __fastcall HookedVehiclePoolCreate(void* pool, void* edx, void* pVehicleInfo);
    static int __fastcall HookedVehiclePoolDelete(void* pool, void* edx, uint16_t vehicleId);

    void OnVehicleStreamedIn(void* pool, uint16_t vehicleId, int32_t baseModelId);
    void OnVehicleStreamedOut(uint16_t vehicleId);

    static inline VehicleLoader* instance_ = nullptr;

    void* origVehPoolCreate_ = nullptr;
    void* origVehPoolDelete_ = nullptr;
    void* targetCreateAddr_  = nullptr;
    void* targetDeleteAddr_  = nullptr;
    bool  hooksInstalled_    = false;

    std::mutex                     pendingMutex_;
    std::deque<PendingVehicleSwap> pendingSwaps_;

    // customModelId -> LoadedCustomModel
    std::unordered_map<uint16_t, LoadedCustomModel> loadedModels_;
    // internalSlot -> customModelId (for quick lookup/occupancy checks)
    std::unordered_map<int32_t, uint16_t>           slotToCustomId_;
    // SA-MP vehicleId -> assigned customModelId (0 entries are erased)
    std::unordered_map<uint16_t, uint16_t>          vehicleAssignments_;
    // SA-MP vehicleId -> original vanilla baseModelId captured at stream-in
    std::unordered_map<uint16_t, int32_t>           vehicleBaseModels_;
};

} // namespace customveh
