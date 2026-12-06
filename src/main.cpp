/*
 * Project: CustomVehClient & CustomVehServer
 * Copyright (c) 2026 ScsRoy. All Rights Reserved.
 * Proprietary and Confidential. Unauthorized copying is strictly prohibited.
 */

#include "downloader.h"
#include "logger.h"
#include "protocol.h"
#include "samp_compat.h"
#include "vehicle_loader.h"

#include <WinSock2.h>
#include <WS2tcpip.h>
#include <Windows.h>

#include <RakHook/rakhook.hpp>
#include <RakHook/wrappers/minhook.hpp>
#include <RakNet/BitStream.h>
#include <RakNet/PacketEnumerations.h>
#include <RakNet/PacketPriority.h>

#include <MinHook.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace customveh {

namespace {

using RakHook    = rakhook::hooker<rakhook::wrappers::minhook>;
using GameLoopFn = void(__cdecl*)();

// CGame::Process (GTA SA 1.0 US main game loop).
// IMPORTANT: Never hook WndProc, DirectX Present/Reset, or ImGui (avoids conflicts with OMP-CEF).
constexpr uintptr_t kGtaGameProcessAddr = 0x53BEE0;
constexpr uint32_t  kChatColorInfo      = 0xFF4FC3F7; // ARGB light blue
constexpr uint64_t  kHelloCooldownMs    = 3000;       // Minimum debounce between CLIENT_HELLO packets

struct RawIncomingPacket {
    std::vector<uint8_t> bytes;
    uint32_t             senderBinaryAddress = 0; // RakNet PlayerID::binaryAddress (network byte order)
    uint16_t             senderPort          = 0; // RakNet PlayerID::port (host byte order)
};

std::string FormatServerAutoBaseUrl(uint32_t binaryAddress, uint16_t port) {
    if (binaryAddress == 0 || binaryAddress == 0xFFFFFFFFu || port == 0) {
        return {};
    }
    IN_ADDR inAddr{};
    inAddr.S_un.S_addr = binaryAddress;

    char ipBuf[INET_ADDRSTRLEN]{};
    if (!inet_ntop(AF_INET, &inAddr, ipBuf, sizeof(ipBuf))) {
        return {};
    }

    char urlBuf[128]{};
    std::snprintf(urlBuf, sizeof(urlBuf), "http://%s:%u/", ipBuf, static_cast<unsigned>(port));
    return std::string(urlBuf);
}

class PluginApp {
public:
    bool StartAsyncInit() {
        stopRequested_.store(false, std::memory_order_release);
        initThread_ = CreateThread(nullptr, 0, &InitThreadEntry, this, 0, nullptr);
        return initThread_ != nullptr;
    }

    void Shutdown(bool processTerminating) {
        stopRequested_.store(true, std::memory_order_release);

        if (processTerminating) {
            // During process termination (lpReserved != nullptr), Windows has already terminated
            // other threads and holds the loader lock. Never wait/join threads here.
            if (initThread_) {
                CloseHandle(initThread_);
                initThread_ = nullptr;
            }
            Logger::Info("PluginApp: process terminating; closing log");
            Logger::Shutdown();
            return;
        }

        if (initThread_) {
            WaitForSingleObject(initThread_, 3000);
            CloseHandle(initThread_);
            initThread_ = nullptr;
        }

        downloader_.Shutdown();

        // Remove our hooks cleanly before RakHook::destroy() calls MH_Uninitialize().
        if (gameLoopHookInstalled_) {
            MH_DisableHook(reinterpret_cast<void*>(kGtaGameProcessAddr));
            MH_RemoveHook(reinterpret_cast<void*>(kGtaGameProcessAddr));
            gameLoopHookInstalled_ = false;
            origGameLoop_          = nullptr;
        }

        vehicleLoader_.ResetAll(false);
        vehicleLoader_.RemoveHooks();

        if (rakhookReady_) {
            RakHook::destroy();
            rakhookReady_ = false;
        } else if (minhookInitialized_) {
            rakhook::wrappers::minhook::uninitialize();
        }
        minhookInitialized_ = false;

        SampCompat::ClearChatQueue();
        Logger::Info("PluginApp: shutdown complete");
        Logger::Shutdown();
    }

private:
    static DWORD WINAPI InitThreadEntry(LPVOID param) {
        static_cast<PluginApp*>(param)->InitWorker();
        return 0;
    }

    void RegisterExtraRakHookVersions() {
        // Add SA-MP 0.3.7-R5 (missing from upstream RakHook 2.0) and fix 0.3.DL-R1 rakclient offset (0x2C).
        RakHook::versions.add_version(0xCBC90, {
            .samp_info           = 0x26EB94,
            .rakclient_interface = 0x0,
            .handle_rpc_packet   = 0x3ADE0,
            .alloc_packet        = 0x382D0,
            .offset_packets      = 0xDB6,
            .write_lock          = 0x39600,
            .write_unlock        = 0x39640
        });

        RakHook::versions.add_version(0xFDB60, {
            .samp_info           = 0x2ACA24,
            .rakclient_interface = 0x2C,
            .handle_rpc_packet   = 0x3A8A0,
            .alloc_packet        = 0x37D90,
            .offset_packets      = 0xDB6,
            .write_lock          = 0x390C0,
            .write_unlock        = 0x39100
        });
    }

    void InitWorker() {
        const auto gtaDir = Logger::GetGtaDirectory();
        Logger::Init(gtaDir);
        Logger::InstallCrashDiagnostics();
        Logger::Info("CustomVehClient.asi attached (GTA dir='%s', gGameState=%d)",
                     gtaDir.string().c_str(), static_cast<int>(SampCompat::GetGtaGameState()));

        // Wait until BOTH samp.dll is loaded AND GTA SA has finished startup/loading
        // (gGameState == 9 / GS_PLAYING_GAME at 0xC8D4C0).
        // Deferring all hooks until state == 9 prevents early-init races with samp.dll,
        // WM_KILLFOCUS during window creation, and OMP-CEF initialization.
        while (!stopRequested_.load(std::memory_order_acquire)) {
            if (GetModuleHandleA("samp.dll") != nullptr && SampCompat::IsGtaGameReady()) {
                break;
            }
            Sleep(50);
        }

        if (stopRequested_.load(std::memory_order_acquire)) {
            return;
        }

        if (!SampCompat::Detect()) {
            Logger::Error("Unsupported or unrecognized samp.dll (base=0x%08X, EP=0x%X)",
                          static_cast<uint32_t>(SampCompat::GetBaseAddress()),
                          SampCompat::GetEntryPoint());
            return;
        }

        Logger::Info("Detected %s (base=0x%08X, EP=0x%X) after GS_PLAYING_GAME (state=9)",
                     SampCompat::GetVersionName(),
                     static_cast<uint32_t>(SampCompat::GetBaseAddress()),
                     SampCompat::GetEntryPoint());

        RegisterExtraRakHookVersions();
        RakHook::versions.update();
        if (!RakHook::versions.valid()) {
            Logger::Error("RakHook version_manager rejected samp.dll EP=0x%X", SampCompat::GetEntryPoint());
            return;
        }

        // Background downloader emits chat status via thread-safe queue (flushed strictly on main thread).
        downloader_.Init(gtaDir, [](const std::string& statusMsg) {
            SampCompat::EnqueueChatMessage(kChatColorInfo, statusMsg);
        });

        // Wait until SA-MP CNetGame & RakClientInterface are non-null before installing any hooks.
        while (!stopRequested_.load(std::memory_order_acquire)) {
            if (SampCompat::IsRakClientReady()) {
                break;
            }
            Sleep(50);
        }

        if (stopRequested_.load(std::memory_order_acquire)) {
            return;
        }

        // Initialize MinHook once through RakHook's wrapper so both RakHook and our hooks share it safely.
        if (!rakhook::wrappers::minhook::initialize()) {
            Logger::Error("Failed to initialize MinHook");
            return;
        }
        minhookInitialized_ = true;

        // Hook ONLY CGame::Process (0x53BEE0) for main-thread work — NO WndProc, DirectX, or ImGui hooks.
        void* gameLoopTarget = reinterpret_cast<void*>(kGtaGameProcessAddr);
        if (MH_CreateHook(gameLoopTarget, reinterpret_cast<void*>(&HookedGameLoop),
                          reinterpret_cast<void**>(&origGameLoop_)) != MH_OK ||
            MH_EnableHook(gameLoopTarget) != MH_OK) {
            Logger::Error("Failed to hook CGame::Process at 0x%08X", static_cast<uint32_t>(kGtaGameProcessAddr));
            return;
        }
        gameLoopHookInstalled_ = true;

        Logger::Info("CGame::Process (0x53BEE0) hooked in GS_PLAYING_GAME; completing RakHook init on main thread");
    }

    static void __cdecl HookedGameLoop() {
        auto* self = instance_;
        if (!self || !self->origGameLoop_) {
            return;
        }
        self->origGameLoop_();
        self->OnMainThreadTick();
    }

    void SendRawPacket(const std::vector<uint8_t>& payload, const char* label) {
        if (!rakhookReady_ || !RakHook::orig || payload.empty()) {
            return;
        }
        RakNet::BitStream bs;
        bs.Write(reinterpret_cast<const char*>(payload.data()), static_cast<int>(payload.size()));
        const bool sent = RakHook::send(&bs, HIGH_PRIORITY, RELIABLE_ORDERED, 0);
        Logger::Info("TX Packet 225 [%s] (%zu bytes) -> %s",
                     label, payload.size(), sent ? "OK" : "FAILED");
    }

    void ResetSessionState(const char* reason) {
        Logger::Info("Resetting session state (%s)", reason);
        helloSent_          = false;
        seenConnectedState_ = false;
        syncInProgress_     = false;
        expectedModels_     = 0;
        syncBaseUrl_.clear();
        stagingModels_.clear();

        downloader_.CancelCurrentBatch();
        vehicleLoader_.ResetAll(true);
    }

    void TryInitializeRakHook() {
        if (rakhookReady_) {
            return;
        }
        if (!SampCompat::IsRakClientReady()) {
            return;
        }
        if (!RakHook::initialize()) {
            return;
        }

        rakhookReady_ = true;
        Logger::Info("RakHook initialized successfully on main thread (RakClient=%p)",
                     static_cast<void*>(RakHook::orig));

        // Install CVehiclePool stream-in/out hooks now that samp.dll & RakHook are active.
        vehicleLoader_.InstallHooks();

        // Intercept ONLY Packet 225 (and passively observe connection lifecycle packets).
        // Packet 220 (OMP-CEF) and all other packets pass through completely untouched.
        RakHook::on_receive_packet += [this](Packet* packet) -> bool {
            if (!packet || !packet->data || packet->length == 0) {
                return true;
            }

            const uint8_t pktId = packet->data[0];

            if (pktId == ID_CONNECTION_REQUEST_ACCEPTED) {
                connectedNotified_.store(true, std::memory_order_release);
                return true;
            }
            if (pktId == ID_DISCONNECTION_NOTIFICATION || pktId == ID_CONNECTION_LOST) {
                disconnectNotified_.store(true, std::memory_order_release);
                return true;
            }

            if (pktId == proto::PACKET_ID) {
                RawIncomingPacket item;
                item.bytes.assign(packet->data, packet->data + packet->length);
                item.senderBinaryAddress = packet->playerId.binaryAddress;
                item.senderPort          = packet->playerId.port;
                {
                    std::lock_guard<std::mutex> lock(packetQueueMutex_);
                    incomingPackets_.push_back(std::move(item));
                }
                // Consume Packet 225 so samp.dll ignores it cleanly without touching Packet 220 (OMP-CEF).
                return false;
            }

            return true;
        };
    }

    void HandlePacket225(const RawIncomingPacket& pkt) {
        const auto& bytes = pkt.bytes;
        if (bytes.size() < 2 || bytes[0] != proto::PACKET_ID) {
            return;
        }

        const uint8_t  subId   = bytes[1];
        const uint8_t* payload = bytes.data() + 2;
        const size_t   payLen  = bytes.size() - 2;

        switch (subId) {
        case proto::PKT_MODEL_SYNC_START: {
            proto::ModelSyncStart start{};
            if (!proto::ParseModelSyncStart(payload, payLen, start)) {
                Logger::Error("RX Packet 225 [SYNC_START]: malformed payload (%zu bytes)", payLen);
                return;
            }

            std::string resolvedUrl = start.baseUrl;
            if (resolvedUrl.empty()) {
                resolvedUrl = FormatServerAutoBaseUrl(pkt.senderBinaryAddress, pkt.senderPort);
                if (resolvedUrl.empty()) {
                    Logger::Error("RX Packet 225 [SYNC_START]: baseUrl empty and RakNet sender endpoint invalid (addr=0x%08X, port=%u)",
                                  pkt.senderBinaryAddress, static_cast<unsigned>(pkt.senderPort));
                } else {
                    Logger::Info("RX Packet 225 [SYNC_START]: baseUrl empty -> auto-resolved from server endpoint to '%s' (totalModels=%u)",
                                 resolvedUrl.c_str(), start.totalModels);
                }
            } else {
                Logger::Info("RX Packet 225 [SYNC_START]: using server baseUrl='%s' (totalModels=%u)",
                             resolvedUrl.c_str(), start.totalModels);
            }

            downloader_.CancelCurrentBatch();
            stagingModels_.clear();
            stagingModels_.reserve(start.totalModels);
            expectedModels_ = start.totalModels;
            syncBaseUrl_    = std::move(resolvedUrl);
            syncInProgress_ = true;
            break;
        }

        case proto::PKT_MODEL_DEF: {
            proto::ModelDef def{};
            if (!proto::ParseModelDef(payload, payLen, def)) {
                Logger::Error("RX Packet 225 [MODEL_DEF]: malformed or unsafe filename (%zu bytes)", payLen);
                return;
            }
            Logger::Info("RX Packet 225 [MODEL_DEF]: custom=%u, base=%u, dff='%s' (0x%08X), txd='%s' (0x%08X)",
                         def.customModelId, def.baseModelId,
                         def.dffName.c_str(), def.dffCrc32,
                         def.txdName.c_str(), def.txdCrc32);

            if (!syncInProgress_) {
                Logger::Warn("RX Packet 225 [MODEL_DEF] outside SYNC_START; buffering anyway");
            }
            stagingModels_.push_back(std::move(def));
            break;
        }

        case proto::PKT_MODEL_SYNC_END: {
            Logger::Info("RX Packet 225 [SYNC_END]: received %zu/%u model definitions (resolvedUrl='%s')",
                         stagingModels_.size(), static_cast<size_t>(expectedModels_), syncBaseUrl_.c_str());
            syncInProgress_ = false;

            if (stagingModels_.empty()) {
                SendRawPacket(proto::BuildClientReady(0), "CLIENT_READY");
            } else if (syncBaseUrl_.empty()) {
                Logger::Error("RX Packet 225 [SYNC_END]: cannot start download because resolved baseUrl is empty");
                SendRawPacket(proto::BuildClientReady(0), "CLIENT_READY");
                stagingModels_.clear();
            } else {
                downloader_.StartBatch(syncBaseUrl_, std::move(stagingModels_));
                stagingModels_.clear();
            }
            break;
        }

        case proto::PKT_VEH_SET_MODEL: {
            proto::VehSetModel msg{};
            if (!proto::ParseVehSetModel(payload, payLen, msg)) {
                Logger::Error("RX Packet 225 [VEH_SET_MODEL]: malformed payload (%zu bytes)", payLen);
                return;
            }
            Logger::Info("RX Packet 225 [VEH_SET_MODEL]: vehicleId=%u -> customModelId=%u",
                         msg.vehicleId, msg.customModelId);
            vehicleLoader_.QueueVehicleCustomModel(msg.vehicleId, msg.customModelId);
            break;
        }

        default:
            Logger::Warn("RX Packet 225: unknown subId=0x%02X (%zu bytes)", subId, payLen);
            break;
        }
    }

    void OnMainThreadTick() {
        if (stopRequested_.load(std::memory_order_acquire) || !SampCompat::IsGtaGameReady()) {
            return;
        }

        TryInitializeRakHook();
        if (!rakhookReady_) {
            return;
        }

        // Flush any chat messages queued by the background downloader thread.
        SampCompat::FlushChatQueue();

        // Detect genuine disconnects ONLY:
        // - Explicit RakNet disconnect/timeout packet, OR
        // - CNetGame::GetState() previously reached CONNECTED and subsequently left CONNECTED.
        // This prevents WAITJOIN -> CONNECTED from causing a false disconnect & duplicate CLIENT_HELLO.
        const bool isConnected = SampCompat::IsConnectedToServer();
        const bool rakNetDisconnected = disconnectNotified_.exchange(false, std::memory_order_acq_rel);
        if (rakNetDisconnected) {
            ResetSessionState("raknet disconnect");
        } else if (seenConnectedState_ && !isConnected) {
            ResetSessionState("gamestate left CONNECTED");
        }

        if (isConnected) {
            seenConnectedState_ = true;
        }

        // Send PKT_CLIENT_HELLO strictly once per connection session with >= 3s debounce guard.
        const bool justAccepted = connectedNotified_.exchange(false, std::memory_order_acq_rel);
        if ((isConnected || justAccepted) && !helloSent_) {
            const uint64_t nowMs = GetTickCount64();
            if (lastHelloTickMs_ == 0 || (nowMs - lastHelloTickMs_) >= kHelloCooldownMs) {
                helloSent_       = true;
                lastHelloTickMs_ = nowMs;
                SendRawPacket(proto::BuildClientHello(proto::PROTOCOL_VERSION), "CLIENT_HELLO");
            }
        }

        // Process all queued Packet 225 messages strictly on the main game thread.
        std::deque<RawIncomingPacket> packets;
        {
            std::lock_guard<std::mutex> lock(packetQueueMutex_);
            packets.swap(incomingPackets_);
        }
        for (const auto& pkt : packets) {
            HandlePacket225(pkt);
        }

        // Execute queued per-vehicle model swaps strictly on the main game thread.
        vehicleLoader_.ProcessPendingSwaps();

        // Poll completed HTTP download batch and load into RenderWare / CModelInfo on the main thread.
        CompletedBatch batch;
        if (downloader_.PollCompletedBatch(batch)) {
            const uint16_t loadedCount = vehicleLoader_.LoadBatch(batch.models);

            char chatBuf[160];
            std::snprintf(chatBuf, sizeof(chatBuf),
                          "[CustomVeh] %u model kendaraan kustom siap digunakan.",
                          loadedCount);
            SampCompat::EnqueueChatMessage(kChatColorInfo, chatBuf);
            SampCompat::FlushChatQueue();

            SendRawPacket(proto::BuildClientReady(loadedCount), "CLIENT_READY");
        }
    }

public:
    static inline PluginApp* instance_ = nullptr;

private:
    HANDLE            initThread_            = nullptr;
    std::atomic<bool> stopRequested_{false};
    bool              minhookInitialized_    = false;
    bool              gameLoopHookInstalled_ = false;
    bool              rakhookReady_          = false;
    GameLoopFn        origGameLoop_          = nullptr;

    std::atomic<bool> connectedNotified_{false};
    std::atomic<bool> disconnectNotified_{false};
    bool              seenConnectedState_    = false;
    bool              helloSent_             = false;
    uint64_t          lastHelloTickMs_       = 0;

    bool                         syncInProgress_ = false;
    uint16_t                     expectedModels_ = 0;
    std::string                  syncBaseUrl_;
    std::vector<proto::ModelDef> stagingModels_;

    std::mutex                    packetQueueMutex_;
    std::deque<RawIncomingPacket> incomingPackets_;

    Downloader    downloader_;
    VehicleLoader vehicleLoader_;
};

std::unique_ptr<PluginApp> g_app;

} // namespace

} // namespace customveh

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ulReasonForCall, LPVOID lpReserved) {
    switch (ulReasonForCall) {
    case DLL_PROCESS_ATTACH:
        DisableThreadLibraryCalls(hModule);
        customveh::g_app = std::make_unique<customveh::PluginApp>();
        customveh::PluginApp::instance_ = customveh::g_app.get();
        customveh::g_app->StartAsyncInit();
        break;

    case DLL_PROCESS_DETACH:
        if (customveh::g_app) {
            const bool terminating = (lpReserved != nullptr);
            customveh::g_app->Shutdown(terminating);
            if (!terminating) {
                customveh::PluginApp::instance_ = nullptr;
                customveh::g_app.reset();
            }
        }
        break;

    default:
        break;
    }
    return TRUE;
}
