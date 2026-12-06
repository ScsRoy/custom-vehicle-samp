# CustomVehSuite — Dynamic Custom Vehicle System (`CustomVehClient` & `CustomVehServer`)

> **Project Version:** `0.1.0` (`CustomVehSuite`)  
> **Target Platform:** Windows 32-bit (`Win32 / x86`), (`Win64 / x64`)
> Linux (`linux / .so`) — GTA San Andreas 1.0 US (`SA-MP` & `open.mp`)  
> **Language & Standard:** C++20 (MSVC) · Pawn AMX Integration (Gamemode)  
> **License:** Proprietary — All Rights Reserved (`Copyright (c) 2026 ScsRoy`)  
> **Document Status:** Technical Documentation & Server Implementation Proposal Attachment

---

## Visual Showcase (Before & After)

| Before (Vanilla Base Model) | After (`CustomVehSuite` Live Model Swap) |
| :---: | :---: |
| ![Before - Vanilla Base Vehicle](./BEFORE.jpeg) | ![After - Custom Vehicle Live Swap](./AFTER.jpeg) |

* **Per-Entity Live Swap:** The vanilla SUV base model is dynamically replaced with a custom high-detail SUV model on that specific vehicle instance without globally replacing other vanilla vehicles.
* **State & Visual Preservation:** Original vehicle paint color and positioning are preserved seamlessly.
* **OMP-CEF Coexistence:** Rendered cleanly alongside the server's active CEF HUD with zero UI/DirectX hook conflicts.

---

## 1. Executive Summary

### 1.1 Project Overview
**CustomVehSuite** (`v0.1.0`) is an integrated C++20 Client–Server plugin ecosystem composed of two coordinated modules:
- **`CustomVehClient.asi`** (Client ASI Plugin): A GTA San Andreas / SA-MP client plugin that receives custom vehicle asset definitions over a dedicated RakNet packet (**Packet ID `225` / `0xE1`**), downloads and verifies `.dff` and `.txd` assets asynchronously in the background, dynamically loads them into unoccupied `CModelInfo` slots, and performs **per-entity live visual model swaps** keyed by `vehicleId`.
- **`CustomVehServer.dll`** (Server Legacy Plugin for `SA-MP` / `open.mp`): A server-side plugin providing an **Embedded HTTP/1.1 File Server** built on Winsock2 and an **In-Memory IEEE 802.3 CRC32 Cache**, exposed directly to the Pawn Gamemode via 4 AMX `native` functions for secure, verified vehicle asset distribution.

### 1.2 Problem Statement
Standard SA-MP and open.mp servers face several structural constraints when deploying custom vehicle models:
1. **Vanilla GTA SA Vehicle Pool Limit (IDs `400–611`):** The stock engine allocates only 212 entries in `ms_vehicleModelInfoStore`. Replacing a model via local modpacks overwrites every instance of that vehicle ID across the entire map and complicates content updates.
2. **SA-MP Client Version Fragmentation:** Native custom model streaming exists only in `0.3.DL`, whereas many communities operate on `0.3.7` (`R1`, `R3-1`, `R5`) or `open.mp` with heterogeneous player client installations.
3. **Asset Distribution Risk & UI Plugin Conflicts:** Manual mod distribution is prone to corrupted or outdated files, while client plugins that hook `WndProc`, DirectX `Present/Reset`, or `ImGui` frequently conflict with modern UI frameworks such as **OMP-CEF**.

### 1.3 Value Proposition
Deploying **CustomVehClient** and **CustomVehServer** delivers measurable operational and technical advantages for server owners and developers:
- **Per-Entity Exclusive Vehicles (No Global Overwrites):** Two vehicles sharing the same vanilla `baseModelId` (e.g., `411` Infernus) can render completely differently—one remaining vanilla while the other uses a custom model—because swapping occurs at the individual `vehicleId` instance level in client memory.
- **Zero-Touch Automatic Distribution & Bandwidth Efficiency:** Players never need to manually download or install modpacks. Assets are fetched automatically over HTTP/HTTPS and stored in a local cache (`CustomVehCache`) validated with **IEEE 802.3 CRC32** checksums, preventing redundant downloads on subsequent sessions.
- **Multi-Version SA-MP Support & Safe OMP-CEF Coexistence:** A single `.asi` binary automatically detects and fully supports `SA-MP 0.3.7-R1`, `0.3.7-R3-1`, `0.3.7-R5`, and `0.3.DL-R1`, and is architected to coexist cleanly with **OMP-CEF** (using Packet ID `225` separate from OMP-CEF `220`, with zero `WndProc`, DirectX, or `ImGui` hooks).
- **Flexible Hosting Architecture (Embedded HTTP or External CDN):** Small-to-mid-sized servers can run the built-in HTTP server inside `CustomVehServer.dll` immediately (even sharing the same port number on TCP as the game server's UDP port for automatic URL resolution), while large-scale deployments can point clients to an external HTTP/HTTPS CDN via `baseUrl`.
- **Graceful Vanilla Fallback:** Because the server continues managing vehicle entities using vanilla model IDs (`400–611`), players without `CustomVehClient.asi` installed continue playing smoothly without crashes and simply see each vehicle's vanilla `baseModelId`.

---

## 2. Core Features

### 2.1 Client-Side (`CustomVehClient.asi`)
- **Automatic `samp.dll` Version Detection:** Reads `AddressOfEntryPoint` from the `samp.dll` PE header to identify the client version (`0.3.7-R1`, `0.3.7-R3-1`, `0.3.7-R4`, `0.3.7-R5`, `0.3.DL-R1`) and select its verified offset table, including custom RakHook version registration (`0.3.7-R5` support and the `rakclient_interface = 0x2C` offset fix for `0.3.DL-R1`).
- **Deferred Safe Initialization:** Waits asynchronously until `samp.dll` is loaded, GTA SA reaches `GS_PLAYING_GAME` (`0xC8D4C0 == 9`), and both `CNetGame` and the `RakClientInterface` vtable are valid before installing any hooks.
- **Asynchronous Asset Downloader (WinHTTP):** Downloads `.txd` and `.dff` assets on a dedicated background worker thread (supporting HTTP/HTTPS, automatic redirects, Windows 7 proxy fallback, temporary `.part` writes with atomic rename, and clean cancellation on disconnect or new sync batches).
- **Local Caching & IEEE 802.3 CRC32 Verification:** Stores assets under `<GTA_SA_DIR>\CustomVehCache\`. Matching local hashes produce an instant `CACHE HIT`; mismatched files (`CACHE STALE`) are re-downloaded and re-verified against the server-supplied CRC32 before replacing the cached file.
- **Automatic Base URL Resolution:** When `PKT_MODEL_SYNC_START` provides an empty `baseUrl`, the client automatically constructs `http://<server_ip>:<server_port>/` from the RakNet sender endpoint (`Packet::playerId`).
- **Dynamic `CModelInfo` Injection Beyond the Vanilla Vehicle Pool:**
  - Scans descending for free model slots from `min(GetModelInfoCount(), 20000) - 1` down to `1000`, dynamically recognizing table relocations made by **Fastman92 Limit Adjuster (FLA)**.
  - Allocates 16-byte aligned heap-backed `CVehicleModelInfoRaw` structures (`0x308` bytes via `_aligned_malloc`) to avoid overflowing the 212-entry `ms_vehicleModelInfoStore`.
  - Clones base attributes from `baseModelId` (`400–611`), loads `.txd` via `RwStreamOpen` + `CTxdStore::LoadTxd(slot, stream)` (bypassing the infinite-loop bug in `CTxdStore::LoadTxd(slot, filename)` at `0x7320B0`), and loads `.dff` via `RpClumpStreamRead` + `CVehicleModelInfo::SetClump`.
  - Locks custom slots in `CStreaming::ms_aInfoForModel` with `GAME_REQUIRED | KEEP_IN_MEMORY` (`0x0A`) and `loadState = 1`.
- **Live Per-Vehicle Swapping & Stream-In/Stream-Out Persistence:**
  - Hooks `CVehiclePool::Create` and `CVehiclePool::Delete` to track vehicle streaming. Model swapping executes **after** `samp.dll` finishes creating the vehicle with its vanilla ID (`400–611`).
  - Supports deferred swaps when `PKT_VEH_SET_MODEL` arrives before a vehicle streams in or before a download batch finishes (`ReapplyStreamedVehicles`).
  - Supports reverting individual vehicles to vanilla (`customModelId == 0`) as well as full restoration and memory cleanup on disconnect/unload (`ResetAll`).
- **GTA SA Engine Stability Safeguards:**
  - Validates `m_pColData` on embedded `.dff` collision models; if missing or invalid, borrows `baseModelId`'s collision as non-owned (while locking the base model refcount) or falls back to `CTempColModels::ms_colModelBBox` (`0x968A00`).
  - Ensures inherited `m_nWheelModelIndex` assets are resident in `CStreaming`.
  - Preserves all 4 vehicle color slots (`+0x434..+0x437`), `m_pHandlingData` (`+0x384`), and the visibility flag (`0x80`).
  - Rebuilds hierarchy nodes (`CAutomobile::SetupModelNodes` `0x6A0770`) and invokes virtual `SetupSuspensionLines` (`vtable[48]` / `0x6A65D0`), preventing the `0x006AABE8` PreRender crash.
  - Verifies matching `m_nVehicleType` prior to swapping and checks remaining `CVehicleStructure::m_pInfoPool` capacity (retaining at least `4` headroom slots).
- **In-Game Chat Notifications & VEH Crash Diagnostics:** Queues thread-safe status notifications to SA-MP chat (flushed on the main thread) and installs a Vectored Exception Handler (`AddVectoredExceptionHandler`) that logs detailed `EXCEPTION_ACCESS_VIOLATION` diagnostics (faulting module+offset, 16 bytes around EIP, top-of-stack return address, CPU registers, and `gGameState`) to `CustomVehClient.log`.

### 2.2 Server-Side (`CustomVehServer.dll`)
- **Embedded HTTP/1.1 Server (Winsock2):** Lightweight background TCP server binding `0.0.0.0:<port>` (default `7777`) with a non-blocking `select()` accept loop (100 ms poll interval), detached worker thread per connection, 64 KB chunked file streaming (`application/octet-stream`), `TCP_NODELAY`, and 10-second send/receive timeouts.
- **In-Memory IEEE 802.3 CRC32 Asset Cache (`Crc32Cache`):** Scans the configured mods directory for `.dff` and `.txd` files, hashes each file in 64 KB chunks, stores sizes and absolute paths in a thread-safe map, supports atomic runtime refreshes (`CVehSrv_RefreshCache`), and performs case-insensitive lookups.
- **Layered File-Serving Security:** Allows only `GET` and `HEAD` HTTP methods, rejects path traversal (`..`, `/`, `\`) both before and after URL-decoding, blocks embedded NUL bytes (`%00`), strictly enforces `.dff`/`.txd` extensions, and serves only files indexed in `Crc32Cache`.
- **4 Ready-to-Use AMX Natives for Gamemodes:** Exposes `CVehSrv_StartHttp`, `CVehSrv_StopHttp`, `CVehSrv_RefreshCache`, and `CVehSrv_GetFileCRC32` via `samp-plugin-sdk`.
- **Dual-Channel Logging (Console & File):** Writes lifecycle and warning/error events to both server console (`logprintf`) and `CustomVehServer.log`, while high-frequency indexing and HTTP access events (200/404/403) go exclusively to `CustomVehServer.log` to keep the server console clean.

---

## 3. System Architecture & Workflow

### 3.1 High-Level Architecture
The architecture cleanly decouples the **control plane (signaling)** from the **data plane (bulk binary asset transfer)**:
- **Control Plane (UDP / RakNet Packet ID `225`):** Operates between the **Pawn Gamemode** (via a server-side RakNet handler) and **`CustomVehClient.asi`** (via **RakHook**). Carries compact metadata: handshake, model definitions + CRC32 hashes, and per-vehicle assignment commands (`vehicleId -> customModelId`).
- **Data Plane (TCP / HTTP or HTTPS):** Operates between **`CustomVehClient.asi`** (WinHTTP background thread) and **`CustomVehServer.dll`** (Embedded HTTP Server) or an external CDN. Transfers `.dff` and `.txd` binaries without impacting RakNet UDP bandwidth or game server ticks.

```mermaid
flowchart LR
    subgraph Server["SA-MP / open.mp Server (Windows x86)"]
        GM["Pawn Gamemode (.amx) - Vehicle Logic & RakNet Packet 225"]
        SRV["CustomVehServer.dll - 4 AMX Natives + Crc32Cache"]
        HTTP["Embedded HTTP/1.1 Server - TCP 0.0.0.0:7777 (Winsock2)"]
        MODS[("Mods Directory (*.dff, *.txd)")]
        GM -- "AMX Natives (StartHttp, GetFileCRC32, etc.)" --> SRV
        SRV -- "Scan & Hash CRC32" --> MODS
        HTTP -- "64 KB Chunked Stream" --> MODS
        SRV --- HTTP
    end

    subgraph Client["GTA SA 1.0 US Client (Windows x86)"]
        RAK["RakHook + PluginApp - Hook CGame::Process & Packet 225"]
        DL["Downloader (WinHTTP) - Worker Thread + CRC32 Verify"]
        CACHE[("CustomVehCache/ - Local .dff & .txd Cache")]
        LOADER["VehicleLoader - CVehiclePool Hooks & RenderWare"]
        GTA["GTA SA Engine - CModelInfo / CStreaming / CTxdStore"]
        RAK -- "ModelDef Batch" --> DL
        DL <--> CACHE
        DL -- "CompletedBatch (Main Thread)" --> LOADER
        RAK -- "QueueVehicleCustomModel" --> LOADER
        LOADER -- "SetClump / Live Model Swap" --> GTA
    end

    GM <-- "RakNet UDP - Packet ID 225 (0xE1)" --> RAK
    DL -- "HTTP/HTTPS GET /file.txd & /file.dff" --> HTTP
```

### 3.2 End-to-End Workflow (Connection to Rendering)
1. **Server Startup:** Inside `OnGameModeInit`, the Gamemode invokes `CVehSrv_StartHttp(modsDir, port)`. `CustomVehServer.dll` indexes all `.dff`/`.txd` files into `Crc32Cache` and binds the TCP HTTP listener. The Gamemode then queries `CVehSrv_GetFileCRC32` to populate CRC32 values for its registered custom models.
2. **Client Startup:** When loaded by the ASI Loader, `DllMain` starts an async initialization thread that waits until `samp.dll` is present, `gGameState == 9` (`GS_PLAYING_GAME`), and `RakClientInterface` is initialized. MinHook then hooks `CGame::Process` (`0x53BEE0`), and the first main-thread tick initializes RakHook and hooks `CVehiclePool::Create` / `Delete`.
3. **Handshake (`PKT_CLIENT_HELLO`):** Once connected (`CONNECTED` state or `ID_CONNECTION_REQUEST_ACCEPTED`), the client transmits `PKT_CLIENT_HELLO` (`[225, 0x01, protoVer=1]`) strictly once per session with a 3000 ms debounce (`kHelloCooldownMs`).
4. **Model Metadata Synchronization:** The Gamemode responds with:
   - `PKT_MODEL_SYNC_START` (`0x02`) containing `totalModels` and `baseUrl` (leave empty `""` to trigger client auto-resolution to `http://<server_ip>:<server_port>/`).
   - One or more `PKT_MODEL_DEF` (`0x03`) packets carrying `baseModelId`, `customModelId`, `dffCrc32`, `txdCrc32`, `dffName`, and `txdName`.
   - `PKT_MODEL_SYNC_END` (`0x04`).
5. **Asynchronous Asset Download & Verification:** The client starts `Downloader::StartBatch()` on a worker thread. Each `.txd` and `.dff` is checked in `<GTA_SA_DIR>\CustomVehCache\`. Missing or stale files are downloaded via WinHTTP into `<file>.part`, verified against the expected IEEE 802.3 CRC32, and atomically renamed into place.
6. **RenderWare Injection & Readiness Signal:** On the main `CGame::Process` thread, `Downloader::PollCompletedBatch()` retrieves the finished batch. `VehicleLoader::LoadBatch()` loads each TXD into `CTxdStore`, clones `CVehicleModelInfoRaw` into a free internal slot (`1000..19999`), reads the DFF clump via `SetClump`, ensures valid collision and wheel residency, locks the slot in `CStreaming`, re-applies any already-streamed vehicle assignments (`ReapplyStreamedVehicles`), posts a status message to in-game chat, and sends `PKT_CLIENT_READY` (`0x06`) with `loadedCount`.
7. **Per-Vehicle Assignment & Rendering (`PKT_VEH_SET_MODEL`):** Whenever the Gamemode sends `PKT_VEH_SET_MODEL` (`0x05`) for `(vehicleId, customModelId)`, the client records the mapping in `vehicleAssignments_` and swaps the entity on the main thread (`SafeSwapEntityModel`). If the vehicle is not currently streamed in, `HookedVehiclePoolCreate` automatically applies the custom model as soon as the player approaches it.
8. **Disconnect / Unload Cleanup:** Upon receiving `ID_DISCONNECTION_NOTIFICATION`, `ID_CONNECTION_LOST`, or leaving `CONNECTED` state, `ResetSessionState()` cancels any active download, restores all streamed vehicles back to their vanilla `baseModelId`, releases custom slots/TXDs/aligned heap allocations, and clears session state.

```mermaid
sequenceDiagram
    autonumber
    participant Srv as CustomVehServer.dll (HTTP & CRC32)
    participant GM as Pawn Gamemode (RakNet 225)
    participant Cli as CustomVehClient.asi (Main Thread)
    participant DL as Downloader (WinHTTP Thread)
    participant GTA as GTA SA Engine (RenderWare)

    Note over Srv,GM: Phase 1: Server Initialization
    GM->>Srv: CVehSrv_StartHttp("scriptfiles/customveh", 7777)
    Srv-->>GM: 1 (Crc32Cache indexed & TCP :7777 listening)
    GM->>Srv: CVehSrv_GetFileCRC32("custom_car.dff", crc)
    Srv-->>GM: 1 (crc = 0xXXXXXXXX)

    Note over GM,Cli: Phase 2: Handshake & Model Catalog Sync
    Cli->>GM: Packet 225 [0x01 PKT_CLIENT_HELLO] (protoVer=1)
    GM->>Cli: Packet 225 [0x02 PKT_MODEL_SYNC_START] (totalModels, baseUrl)
    loop For each custom model
        GM->>Cli: Packet 225 [0x03 PKT_MODEL_DEF] (baseId, customId, dffCrc, txdCrc, names)
    end
    GM->>Cli: Packet 225 [0x04 PKT_MODEL_SYNC_END]

    Note over Srv,DL: Phase 3: Cache Validation & Async Asset Download
    Cli->>DL: StartBatch(resolvedBaseUrl, models)
    loop For each .txd and .dff (on cache miss or CRC mismatch)
        DL->>Srv: HTTP GET /{filename}
        Srv-->>DL: HTTP 200 OK (64 KB stream)
        DL->>DL: Verify IEEE 802.3 CRC32 & atomic rename .part -> cache
    end
    DL-->>Cli: CompletedBatch ready (PollCompletedBatch)

    Note over Cli,GTA: Phase 4: ModelInfo Injection & Ready Report
    Cli->>GTA: LoadBatch -> CTxdStore + RpClumpStreamRead + SetClump + Lock CStreaming
    Cli->>GM: Packet 225 [0x06 PKT_CLIENT_READY] (loadedCount)

    Note over GM,GTA: Phase 5: Live Per-Vehicle Model Swap
    GM->>Cli: Packet 225 [0x05 PKT_VEH_SET_MODEL] (vehicleId, customModelId)
    Cli->>GTA: SafeSwapEntityModel (DeleteRwObject -> SetModelIndex -> SetupModelNodes & Suspension)
    Note right of GTA: When a vehicle later streams in, HookedVehiclePoolCreate automatically applies customModelId from vehicleAssignments_
```

---

## 4. Gamemode Role & Integration

### 4.1 Role in the Gamemode Ecosystem
Responsibilities across the SA-MP / open.mp server stack are cleanly separated to keep maintenance straightforward:
1. **`CustomVehServer.dll` (Asset Hosting & Hashing Infrastructure):** Runs the embedded HTTP/1.1 file server, indexes `.dff`/`.txd` files, and serves `O(1)` CRC32 lookups to Pawn. It does **not** send or receive RakNet packets and does **not** invoke Pawn callbacks.
2. **Pawn Gamemode (Business Logic & Packet 225 Orchestrator):** Calls the 4 `CustomVehServer.dll` natives, maintains the server-side custom model catalog and per-vehicle assignment state (`vehicleId -> customModelId`), and exchanges **Packet ID `225` (`0xE1`)** with players via a server-side RakNet bridge (such as *Pawn.RakNet* or an `open.mp` packet handler).
3. **`CustomVehClient.asi` (Client Asset & Rendering Executor):** Parses Packet 225 messages, fetches/verifies assets from the server or CDN, injects RenderWare models, and executes per-vehicle visual swaps locally.

> **Repository Audit Note:** A packaged Pawn include file (`.inc`) and server-side RakNet Packet 225 bridge script (`.pwn`) are **not yet included in this C++ repository** (`[To Be Completed]`). All `native` signatures and wire-format definitions below are documented verbatim from `server_plugin/main.cpp` and `src/protocol.h`.

### 4.2 AMX Native Reference (`CustomVehServer.dll`)
All 4 AMX natives registered by `CustomVehServer.dll` in `AmxLoad` (`server_plugin/main.cpp`):

| Native Name | Parameters | Return Value | Description |
| :--- | :--- | :--- | :--- |
| `CVehSrv_StartHttp` | `const modsDir[], port = 7777` | `1` if the HTTP server started (or is already running on the same port); `0` if `modsDir` is empty/invalid, `port` is outside `1..65535`, or socket bind/listen fails. | Scans and refreshes the CRC32 cache for all `.dff`/`.txd` files in `modsDir`, then starts the Embedded HTTP/1.1 Server on TCP `0.0.0.0:<port>`. Calling again on the same port updates `modsDir` without re-binding. |
| `CVehSrv_StopHttp` | *(none)* | `1` | Stops the accept loop, closes the listening socket, waits up to 5 seconds for active HTTP workers to finish, and calls `WSACleanup`. |
| `CVehSrv_RefreshCache` | *(none)* | `int` (count of indexed `.dff`/`.txd` files); `0` if called before `CVehSrv_StartHttp` or if the directory is missing/empty. | Re-scans the last configured `modsDir` non-recursively, recomputes IEEE 802.3 CRC32 hashes, and swaps the in-memory cache atomically (ideal for hot-reloading new assets without restarting the server). |
| `CVehSrv_GetFileCRC32` | `const filename[], &crc32` | `1` if found (writes the 32-bit CRC32 into reference `crc32`); `0` if arguments are invalid or the file is not indexed. | Performs a case-insensitive lookup in `Crc32Cache` to retrieve the IEEE 802.3 CRC32 hash required by `PKT_MODEL_DEF` (`0x03`). |

#### Plugin Lifecycle Exports (`server_plugin/CustomVehServer.def`)
For the SA-MP / open.mp plugin host, `CustomVehServer.dll` exports the 5 standard legacy plugin symbols: `Supports` (`SUPPORTS_VERSION | SUPPORTS_AMX_NATIVES`), `Load`, `Unload`, `AmxLoad`, and `AmxUnload`.

#### Built-In Callbacks & Commands
- **AMX Callbacks:** *None.* `CustomVehServer.dll` does not invoke `amx_Exec`. Client-to-server events (`PKT_CLIENT_HELLO` `0x01` and `PKT_CLIENT_READY` `0x06`) are handled in the Gamemode via your server's incoming RakNet packet callback (`IPacket:225` / `OnIncomingPacket` — `[To Be Completed]` per server RakNet library).
- **Built-In Commands:** *None.* Administrative commands (such as cache reloads or vehicle model changes) are controlled entirely by the Gamemode.

### 4.3 Binary Protocol Reference — Packet `225` (`src/protocol.h`)
All integer fields are encoded in **little-endian** byte order. Strings are **length-prefixed** and **not** null-terminated (`\0`).

#### Protocol Constants
| Constant | Value | Notes |
| :--- | :--- | :--- |
| `PACKET_ID` | `225` (`0xE1`) | Dedicated RakNet packet ID for `CustomVehSuite` (kept separate from OMP-CEF `220`). |
| `PROTOCOL_VERSION` | `1` (`uint16_t`) | Protocol version sent by clients in `PKT_CLIENT_HELLO`. |

#### Sub-Packet & Payload Specification
| Sub-Packet Enum | Code | Direction | Exact Binary Wire Layout (Little-Endian) | C++ Struct | Purpose |
| :--- | :---: | :---: | :--- | :--- | :--- |
| `PKT_CLIENT_HELLO` | `0x01` | C → S | `[u8 225][u8 0x01][u16 protoVer]` (4 bytes) | — | Announces that the player has `CustomVehClient.asi` active and is ready to receive model definitions. Sent once per session (`HIGH_PRIORITY`, `RELIABLE_ORDERED`, channel `0`). |
| `PKT_MODEL_SYNC_START` | `0x02` | S → C | `[u8 225][u8 0x02][u16 totalModels][u16 baseUrlLen][char baseUrl[baseUrlLen]]` | `ModelSyncStart` | Starts a model sync batch, cancels any in-flight download, and defines the asset base URL (send `baseUrlLen = 0` to auto-resolve `http://<server_ip>:<server_port>/`). |
| `PKT_MODEL_DEF` | `0x03` | S → C | `[u8 225][u8 0x03][u16 baseModelId][u16 customModelId][u32 dffCrc32][u32 txdCrc32][u8 dffNameLen][char dffName][u8 txdNameLen][char txdName]` | `ModelDef` | Registers one custom vehicle model. `baseModelId` must be within `400..611`, `customModelId != 0`, and filenames must pass `IsSafeAssetFilename` (max 128 chars, no path separators or `..`). Sending CRC32 `0` skips checksum verification for that file. |
| `PKT_MODEL_SYNC_END` | `0x04` | S → C | `[u8 225][u8 0x04]` (2 bytes) | — | Finalizes model definitions and starts asynchronous cache checking/downloading. If no models were sent, the client immediately replies with `PKT_CLIENT_READY(0)`. |
| `PKT_VEH_SET_MODEL` | `0x05` | S → C | `[u8 225][u8 0x05][u16 vehicleId][u16 customModelId]` (6 bytes) | `VehSetModel` | Assigns a custom model to a specific vehicle instance (`vehicleId` in `0..1999`). Send `customModelId = 0` to restore the vehicle to its vanilla base model. |
| `PKT_CLIENT_READY` | `0x06` | C → S | `[u8 225][u8 0x06][u16 loadedCount]` (4 bytes) | — | Sent by the client once downloading and RenderWare loading finish, reporting how many custom models are ready (`loadedCount`). |

### 4.4 Quick-Start Gamemode Usage Guide

#### A. Server Setup Checklist
1. Copy `CustomVehServer.dll` into your server's `plugins/` folder.
2. Register `CustomVehServer` alongside a server-side RakNet packet handler (e.g., `Pawn.RakNet`):
   - **SA-MP (`server.cfg`):** `plugins CustomVehServer pawnraknet`
   - **open.mp (`config.json`):** add `"CustomVehServer"` (and your RakNet plugin/component) to `pawn.legacy_plugins`.
3. Create a **flat** asset directory such as `scriptfiles/customveh/` and place all `.dff` and `.txd` files directly inside it (no subdirectories).
4. Open **TCP port `7777`** (or your chosen HTTP port) in Windows Firewall / VPS firewall rules, separate from the game server's **UDP port `7777`**.

#### B. Complete Ready-to-Use Pawn Integration Snippet
> **Integration Note:** The 4 `CVehSrv_*` native signatures match `server_plugin/main.cpp` verbatim, and the Packet `225` byte layout matches `src/protocol.h` verbatim. BitStream functions (`BS_New`, `BS_WriteUint8`/`16`/`32`, `BS_WriteString`, `BS_ReadUint8`/`16`, `PR_SendPacket`, `IPacket`) illustrate integration with the third-party **Pawn.RakNet** plugin (`[To Be Completed]` if adapting to another server-side RakNet bridge).

```pawn
// ============================================================================
// 1. CustomVehServer.dll Native Declarations (exact signatures from server_plugin/main.cpp)
// ============================================================================
native CVehSrv_StartHttp(const modsDir[], port = 7777);
native CVehSrv_StopHttp();
native CVehSrv_RefreshCache();
native CVehSrv_GetFileCRC32(const filename[], &crc32);

// Note: IsValidVehicle is built-in on open.mp; uncomment below for legacy SA-MP includes if needed:
// native bool:IsValidVehicle(vehicleid);

// ============================================================================
// 2. Packet 225 (0xE1) Protocol Constants (exact definitions from src/protocol.h)
// ============================================================================
#define CUSTOMVEH_PACKET_ID          225  // 0xE1 (separate from OMP-CEF 220)
#define CUSTOMVEH_PROTO_VERSION      1

#define CV_PKT_CLIENT_HELLO          0x01 // C -> S
#define CV_PKT_MODEL_SYNC_START      0x02 // S -> C
#define CV_PKT_MODEL_DEF             0x03 // S -> C
#define CV_PKT_MODEL_SYNC_END        0x04 // S -> C
#define CV_PKT_VEH_SET_MODEL         0x05 // S -> C
#define CV_PKT_CLIENT_READY          0x06 // C -> S

// ============================================================================
// 3. Model Catalog & Per-Vehicle State Tracking
// ============================================================================
enum E_CUSTOM_VEH_DEF
{
    cvBaseModelId,     // Vanilla GTA SA vehicle model ID (400..611)
    cvCustomModelId,   // Unique non-zero custom model ID (e.g., 20001+)
    cvDffName[64],     // Exact .dff filename inside modsDir
    cvTxdName[64],     // Exact .txd filename inside modsDir
    cvDffCrc32,        // Populated at runtime via CVehSrv_GetFileCRC32
    cvTxdCrc32         // Populated at runtime via CVehSrv_GetFileCRC32
};

new g_CustomModels[2][E_CUSTOM_VEH_DEF] =
{
    { 411, 20001, "infernus_gt.dff", "infernus_gt.txd", 0, 0 },
    { 560, 20002, "sultan_rsx.dff",  "sultan_rsx.txd",  0, 0 }
};

// Tracks active customModelId per vehicle instance (0 = vanilla base model)
new g_VehicleCustomModel[MAX_VEHICLES];

// Tracks which players have completed PKT_CLIENT_READY
new bool:g_PlayerCustomVehReady[MAX_PLAYERS];

// ============================================================================
// 4. Server Lifecycle & CRC32 Cache Helpers
// ============================================================================
stock CustomVeh_PopulateModelCRCs()
{
    for (new i = 0; i < sizeof(g_CustomModels); i++)
    {
        new dffCrc = 0, txdCrc = 0;
        if (CVehSrv_GetFileCRC32(g_CustomModels[i][cvDffName], dffCrc) &&
            CVehSrv_GetFileCRC32(g_CustomModels[i][cvTxdName], txdCrc))
        {
            g_CustomModels[i][cvDffCrc32] = dffCrc;
            g_CustomModels[i][cvTxdCrc32] = txdCrc;
            printf("[CustomVeh] Model %d ready (base=%d, DFF=0x%08x, TXD=0x%08x)",
                g_CustomModels[i][cvCustomModelId], g_CustomModels[i][cvBaseModelId], dffCrc, txdCrc);
        }
        else
        {
            g_CustomModels[i][cvDffCrc32] = 0;
            g_CustomModels[i][cvTxdCrc32] = 0;
            printf("[CustomVeh] WARNING: Missing cached asset for customModelId=%d",
                g_CustomModels[i][cvCustomModelId]);
        }
    }
    return 1;
}

public OnGameModeInit()
{
    // Start embedded HTTP server on TCP 7777 (matching UDP game port enables empty baseUrl auto-resolve)
    if (!CVehSrv_StartHttp("scriptfiles/customveh", 7777))
    {
        print("[CustomVeh] ERROR: Failed to start Embedded HTTP Server!");
    }
    else
    {
        CustomVeh_PopulateModelCRCs();
    }
    return 1;
}

public OnGameModeExit()
{
    CVehSrv_StopHttp();
    return 1;
}

public OnPlayerDisconnect(playerid, reason)
{
    g_PlayerCustomVehReady[playerid] = false;
    return 1;
}

// ============================================================================
// 5. Packet 225 Senders & Global Per-Vehicle Assignment API
// ============================================================================
stock CustomVeh_SendSync(playerid, const baseUrl[] = "")
{
    new total = sizeof(g_CustomModels);
    new urlLen = strlen(baseUrl);

    // 1. PKT_MODEL_SYNC_START: [u8 225][u8 0x02][u16 totalModels][u16 baseUrlLen][char baseUrl[len]]
    new BitStream:bsStart = BS_New();
    BS_WriteUint8(bsStart, CUSTOMVEH_PACKET_ID);
    BS_WriteUint8(bsStart, CV_PKT_MODEL_SYNC_START);
    BS_WriteUint16(bsStart, total);
    BS_WriteUint16(bsStart, urlLen);
    if (urlLen > 0) BS_WriteString(bsStart, baseUrl); // Length-prefixed, no null terminator
    PR_SendPacket(bsStart, playerid, PR_HIGH_PRIORITY, PR_RELIABLE_ORDERED, 0);
    BS_Delete(bsStart);

    // 2. PKT_MODEL_DEF: [u8 225][u8 0x03][u16 baseId][u16 customId][u32 dffCrc][u32 txdCrc][u8 dffLen][dff][u8 txdLen][txd]
    for (new i = 0; i < total; i++)
    {
        new dffLen = strlen(g_CustomModels[i][cvDffName]);
        new txdLen = strlen(g_CustomModels[i][cvTxdName]);

        new BitStream:bsDef = BS_New();
        BS_WriteUint8(bsDef, CUSTOMVEH_PACKET_ID);
        BS_WriteUint8(bsDef, CV_PKT_MODEL_DEF);
        BS_WriteUint16(bsDef, g_CustomModels[i][cvBaseModelId]);
        BS_WriteUint16(bsDef, g_CustomModels[i][cvCustomModelId]);
        BS_WriteUint32(bsDef, g_CustomModels[i][cvDffCrc32]);
        BS_WriteUint32(bsDef, g_CustomModels[i][cvTxdCrc32]);
        BS_WriteUint8(bsDef, dffLen);
        BS_WriteString(bsDef, g_CustomModels[i][cvDffName]);
        BS_WriteUint8(bsDef, txdLen);
        BS_WriteString(bsDef, g_CustomModels[i][cvTxdName]);
        PR_SendPacket(bsDef, playerid, PR_HIGH_PRIORITY, PR_RELIABLE_ORDERED, 0);
        BS_Delete(bsDef);
    }

    // 3. PKT_MODEL_SYNC_END: [u8 225][u8 0x04]
    new BitStream:bsEnd = BS_New();
    BS_WriteUint8(bsEnd, CUSTOMVEH_PACKET_ID);
    BS_WriteUint8(bsEnd, CV_PKT_MODEL_SYNC_END);
    PR_SendPacket(bsEnd, playerid, PR_HIGH_PRIORITY, PR_RELIABLE_ORDERED, 0);
    BS_Delete(bsEnd);
    return 1;
}

stock CustomVeh_SendAssign(playerid, vehicleid, customModelId)
{
    // PKT_VEH_SET_MODEL: [u8 225][u8 0x05][u16 vehicleId][u16 customModelId] (0 = revert to vanilla)
    new BitStream:bs = BS_New();
    BS_WriteUint8(bs, CUSTOMVEH_PACKET_ID);
    BS_WriteUint8(bs, CV_PKT_VEH_SET_MODEL);
    BS_WriteUint16(bs, vehicleid);
    BS_WriteUint16(bs, customModelId);
    PR_SendPacket(bs, playerid, PR_HIGH_PRIORITY, PR_RELIABLE_ORDERED, 0);
    BS_Delete(bs);
    return 1;
}

// Assigns (or clears with 0) a custom model on a specific vehicle and broadcasts to all ready players
stock SetVehicleCustomModel(vehicleid, customModelId)
{
    if (vehicleid < 1 || vehicleid >= MAX_VEHICLES || !IsValidVehicle(vehicleid))
    {
        return 0;
    }

    g_VehicleCustomModel[vehicleid] = customModelId;

    for (new p = 0, maxp = GetPlayerPoolSize(); p <= maxp; p++)
    {
        if (IsPlayerConnected(p) && !IsPlayerNPC(p) && g_PlayerCustomVehReady[p])
        {
            CustomVeh_SendAssign(p, vehicleid, customModelId);
        }
    }
    return 1;
}

// ============================================================================
// 6. Incoming Packet 225 Handler (C -> S)
// ============================================================================
IPacket:CUSTOMVEH_PACKET_ID(playerid, BitStream:bs)
{
    new pktId, subId;
    BS_ReadUint8(bs, pktId);
    BS_ReadUint8(bs, subId);

    if (subId == CV_PKT_CLIENT_HELLO)
    {
        new protoVer;
        BS_ReadUint16(bs, protoVer);
        if (protoVer == CUSTOMVEH_PROTO_VERSION)
        {
            g_PlayerCustomVehReady[playerid] = false;
            // Empty "" baseUrl triggers automatic http://<server_ip>:<server_port>/ resolution on client
            // Or pass an external CDN URL such as "https://cdn.example.com/customveh/"
            CustomVeh_SendSync(playerid, "");
        }
    }
    else if (subId == CV_PKT_CLIENT_READY)
    {
        new loadedCount;
        BS_ReadUint16(bs, loadedCount);
        g_PlayerCustomVehReady[playerid] = true;
        printf("[CustomVeh] Player %d ready with %d custom model(s) loaded.", playerid, loadedCount);

        // Automatically apply all active custom vehicles currently spawned on the server
        for (new v = 1; v < MAX_VEHICLES; v++)
        {
            if (g_VehicleCustomModel[v] != 0 && IsValidVehicle(v))
            {
                CustomVeh_SendAssign(playerid, v, g_VehicleCustomModel[v]);
            }
        }
    }
    return 0;
}
```

#### C. Everyday Gamemode Usage Patterns

1. **Spawning a Per-Entity Custom Vehicle (Without Affecting Other Vanilla Vehicles):**
   ```pawn
   // Both vehicles use vanilla baseModelId 411 (Infernus):
   new vanillaInfernus = CreateVehicle(411, 1958.37, 1343.15, 15.37, 90.0, 1, 1, -1);
   new customInfernus  = CreateVehicle(411, 1964.37, 1343.15, 15.37, 90.0, 3, 1, -1);

   // Only customInfernus renders as custom model 20001 ("infernus_gt.dff"); vanillaInfernus stays stock
   SetVehicleCustomModel(customInfernus, 20001);
   #pragma unused vanillaInfernus
   ```
   > **Tip:** Remember to clear `g_VehicleCustomModel[vehicleid] = 0;` whenever your Gamemode destroys a vehicle (`DestroyVehicle`) so a recycled `vehicleid` does not inherit an old custom assignment.

2. **Reverting a Custom Vehicle Back to Vanilla:**
   ```pawn
   // Sending customModelId = 0 reverts the vehicle cleanly back to its original baseModelId (411)
   SetVehicleCustomModel(customInfernus, 0);
   ```

3. **Hot-Reloading Newly Added or Updated `.dff`/`.txd` Assets Without Restarting the Server:**
   ```pawn
   stock Admin_ReloadCustomVehicleCache()
   {
       // 1. Re-scan modsDir and atomically refresh the in-memory IEEE 802.3 CRC32 cache
       new indexed = CVehSrv_RefreshCache();

       // 2. Refresh cached CRC32 values in g_CustomModels via CVehSrv_GetFileCRC32
       CustomVeh_PopulateModelCRCs();

       printf("[CustomVeh] Hot-reload complete: %d .dff/.txd file(s) indexed.", indexed);
       return indexed;
   }
   ```

---

## 5. Project Structure

### 5.1 Repository Directory Tree
```text
.
├── CMakeLists.txt                     # CMake build configuration (CustomVehSuite v0.1.0, Win32 x86)
├── LICENSE                            # Proprietary License — Copyright (c) 2026 ScsRoy
├── README.md                          # Technical documentation & implementation proposal
├── src/                               # CustomVehClient.asi source code + shared CRC32 module
│   ├── main.cpp                       # DllMain, PluginApp, CGame::Process hook & RakHook Packet 225
│   ├── protocol.h                     # Packet 225 (0xE1) wire format, ByteReader & filename validator
│   ├── samp_compat.h / .cpp           # samp.dll version detection, memory offsets, CVehiclePool & chat
│   ├── vehicle_loader.h / .cpp        # RenderWare TXD/DFF loader, CVehicleModelInfo clone & live swap
│   ├── downloader.h / .cpp            # Background WinHTTP downloader, local cache & CRC32 verifier
│   ├── logger.h / .cpp                # Client logger (CustomVehClient.log) & VEH crash diagnostics
│   └── crc32.h / .cpp                 # IEEE 802.3 CRC32 implementation (shared by Client & Server)
├── server_plugin/                     # CustomVehServer.dll source code (SA-MP / open.mp)
│   ├── main.cpp                       # Plugin SDK entrypoints (Supports/Load/Unload/AmxLoad) & 4 AMX natives
│   ├── http_server.h / .cpp           # Embedded Winsock2 HTTP/1.1 TCP server (64 KB streaming)
│   ├── crc32_cache.h / .cpp           # In-memory CRC32 index & cache for .dff/.txd files
│   ├── server_logger.h / .cpp         # Server logger (CustomVehServer.log & logprintf console)
│   └── CustomVehServer.def            # DLL symbol export definition for SA-MP / open.mp
└── build/                             # Generated CMake / Visual Studio build directory
    └── Release/
        ├── CustomVehClient.asi        # Compiled client ASI binary
        └── CustomVehServer.dll        # Compiled windows server plugin binary
        └── CustomVehServer.so         # Compiled linux server plugin binary
```

### 5.2 Core Module Summary

| Module / File | Target | Technical Responsibility |
| :--- | :--- | :--- |
| `src/main.cpp` | `CustomVehClient` | DLL lifecycle, async init thread, extra RakHook version registration, single `CGame::Process` (`0x53BEE0`) hook, Packet 225 queue, genuine disconnect detection, `CLIENT_HELLO` debounce, and `CLIENT_READY` dispatch. |
| `src/protocol.h` | `CustomVehClient` | Packet 225 (`0x01..0x06`) binary contract, bounds-checked `ByteReader`, `IsSafeAssetFilename` sanitization, and packet parsers/builders. |
| `src/samp_compat.*` | `CustomVehClient` | `samp.dll` version detection via PE EntryPoint, SEH-guarded pointer reads, `CNetGame`/`RakClientInterface`/`CVehiclePool` resolution, direct `CVehiclePool` array lookup (`+0x1134`, `+0x3074`, `+0x4FB4`) with fallbacks, and thread-safe in-game chat queue (max 64 messages). |
| `src/vehicle_loader.*` | `CustomVehClient` | `CVehiclePool::Create` & `Delete` hooks, `CModelInfo` slot allocation (`1000..19999`), aligned heap `CVehicleModelInfoRaw` (`0x308`), SEH-protected RenderWare TXD/DFF loading, collision & wheel borrowing, `SafeSwapEntityModel` (`SetupModelNodes` + `SetupSuspensionLines`), and `ResetAll`. |
| `src/downloader.*` | `CustomVehClient` | Asynchronous HTTP/HTTPS downloads via WinHTTP (`CustomVehClient/1.0`), `CustomVehCache` management, CRC32 cache verification, atomic `.part` writes, batch cancellation, and chat status emission. |
| `src/logger.*` | `CustomVehClient` | Thread-safe logging to `<GTA_SA_DIR>\CustomVehClient.log` and Vectored Exception Handler (`AddVectoredExceptionHandler`) crash diagnostics for `EXCEPTION_ACCESS_VIOLATION`. |
| `src/crc32.*` | **Client & Server** | IEEE 802.3 CRC32 (`0xEDB88320`) with a compile-time 256-entry lookup table and 64 KB buffered streaming file hashing. |
| `server_plugin/main.cpp` | `CustomVehServer` | Legacy SA-MP Plugin SDK lifecycle (`Supports`, `Load`, `Unload`, `AmxLoad`, `AmxUnload`), safe AMX string extraction, and registration of the 4 AMX natives. |
| `server_plugin/http_server.*` | `CustomVehServer` | Multi-threaded TCP HTTP/1.1 listener (`0.0.0.0:<port>`), dual pre/post-decode path-traversal defense, 64 KB streaming, 10 s timeouts, `GET`/`HEAD` handling, and graceful shutdown. |
| `server_plugin/crc32_cache.*` | `CustomVehServer` | Non-recursive `.dff`/`.txd` directory indexing, `IsSafeModelFilename` enforcement, CRC32 computation, and thread-safe case-insensitive asset lookup. |
| `server_plugin/server_logger.*` | `CustomVehServer` | Thread-safe logging to `CustomVehServer.log` and server console (`logprintf`), isolating verbose file/HTTP traffic to the log file only. |

---

## 6. Requirements, Build & Installation

### 6.1 Build Prerequisites & Dependencies
Verified from `CMakeLists.txt` and build metadata (`build/CMakeCache.txt`):
- **Build & Target OS:** Windows (**32-bit / Win32 x86 required**; CMake aborts configuration if not `WIN32` or if `CMAKE_SIZEOF_VOID_P != 4`). Minimum Windows API level: `WINVER=0x0601` (Windows 7 SP1 or later).
- **Compiler:** Microsoft Visual C++ (MSVC) supporting **C++20** (verified with **Visual Studio 17 2022 / Build Tools 2022**). Configured with static MSVC runtime (`MultiThreaded` for Release / `MultiThreadedDebug` for Debug — no external `vcruntime140.dll` dependency).
- **Build System:** **CMake >= 3.20** and **Git** (internet access required during initial configuration to fetch dependencies via `FetchContent`).
- **External Dependencies (fetched automatically via CMake `FetchContent`):**
  - **MinHook** `v1.3.4` (`https://github.com/TsudaKageyu/minhook.git`)
  - **RakHook** branch `master` (`https://github.com/imring/RakHook.git`, configured with `RAKHOOK_WRAPPER_MINHOOK=ON`)
  - **samp-plugin-sdk** branch `master` (`https://github.com/AmyrAhmady/samp-plugin-sdk.git`)
- **Windows System Libraries:** `winhttp.lib` & `ws2_32.lib` (Client); `ws2_32.lib` (Server).

### 6.2 Building from Source
Run the following commands from a Windows terminal (PowerShell or Command Prompt) at the repository root:

```powershell
# 1. Configure CMake (MUST target 32-bit Win32)
cmake -B build -A Win32

# 2. Build both targets (CustomVehClient.asi & CustomVehServer.dll) in Release mode
cmake --build build --config Release
```

Compiled binaries are output to:
- `build\Release\CustomVehClient.asi`
- `build\Release\CustomVehServer.dll`

### 6.3 Server Installation (`SA-MP` / `open.mp` Windows x86)
1. **Copy the Plugin:** Place `CustomVehServer.dll` into your server's `plugins/` directory.
2. **Register the Plugin:**
   - **SA-MP (`server.cfg`):** Add `CustomVehServer` to the `plugins` line.
   - **open.mp (`config.json`):** Add `"CustomVehServer"` to the `pawn.legacy_plugins` array.
3. **Prepare the Asset Directory:** Create a dedicated folder (e.g., `scriptfiles/customveh/`) and place all `.dff` and `.txd` pairs directly inside it (*flat directory*, no nested folders).
4. **Configure Firewall / TCP Port:** When using the Embedded HTTP Server (e.g., default port `7777`), ensure **TCP port `7777`** is open in Windows Firewall / VPS firewall rules (distinct from the game server's UDP port `7777`).
5. **Integrate into the Gamemode:**
   - Declare the 4 `CustomVehServer` natives, start the HTTP server in `OnGameModeInit`, and stop it in `OnGameModeExit`.
   - Connect your server-side Packet ID `225` (`0xE1`) handler (see Section 4.4; `[To Be Completed]` per your server's RakNet library).
6. **Verify Startup:** Launch the server and confirm `[CustomVehServer] Plugin loaded.`, `[CustomVehServer] Registered 4 AMX natives.`, and the HTTP startup / indexed asset count messages in the console and `CustomVehServer.log`.

### 6.4 Client Installation (Players)
1. **Client Prerequisites:**
   - GTA San Andreas **1.0 US** (`gta_sa.exe`).
   - A fully supported SA-MP client version: `0.3.7-R1`, `0.3.7-R3-1`, `0.3.7-R5`, or `0.3.DL-R1`.
   - An **ASI Loader** installed in the GTA San Andreas directory (`[To Be Completed]` for server-specific installer/launcher distribution).
2. **Install the Plugin:** Copy `CustomVehClient.asi` into the GTA San Andreas root directory (or `scripts/` depending on the ASI Loader configuration).
3. **Verify Runtime Operation:** Connect to the server; the client plugin automatically creates:
   - Diagnostic log at `<GTA_SA_DIR>\CustomVehClient.log`
   - Local asset cache folder at `<GTA_SA_DIR>\CustomVehCache\`
   - In-game chat status notifications prefixed with `[CustomVeh]` (download progress and loaded model count).

### 6.5 Configuration & Technical Parameters
This repository **does not use external configuration files** (`.ini`, `.cfg`, or `.json` — `[To Be Completed]` if file-based configuration is desired in future releases). Configuration is driven dynamically via runtime parameters and compile-time constants:

| Parameter / Constant | Code Location | Default / Range | Function |
| :--- | :--- | :--- | :--- |
| `modsDir` (runtime) | `CVehSrv_StartHttp` | Non-empty path string | Directory containing `.dff` and `.txd` files served over HTTP and indexed for CRC32. |
| `port` (runtime) | `CVehSrv_StartHttp` | `7777` (`1..65535`) | Embedded HTTP Server TCP port. Matching the game server's UDP port enables empty `baseUrl` auto-resolution on clients. |
| `baseUrl` (runtime) | `PKT_MODEL_SYNC_START` | `""` (auto) or `http(s)://...` | Asset download base URL; leave empty for server-endpoint auto-resolution, or specify an external HTTP/HTTPS CDN URL. |
| `PACKET_ID` | `src/protocol.h` | `225` (`0xE1`) | Custom RakNet protocol packet ID (must match across Gamemode and Client). |
| `kSafeMaxModelSlots` / `kSafeMinScanSlot` | `src/vehicle_loader.cpp` | `20000` / `1000` | Upper and lower bounds when scanning for free slots in `CModelInfo::ms_modelInfoPtrs` (avoids low vanilla IDs). |
| `kMinVehStructHeadroom` | `src/vehicle_loader.cpp` | `4` | Minimum free slots reserved in `CVehicleStructure::m_pInfoPool` to prevent pool-exhaustion crashes during spawning. |
| `kHelloCooldownMs` | `src/main.cpp` | `3000` ms | Minimum debounce interval between `PKT_CLIENT_HELLO` transmissions. |
| `kSocketTimeoutMs` | `server_plugin/http_server.cpp` | `10000` ms | Per-connection `SO_RCVTIMEO` and `SO_SNDTIMEO` timeout on the server HTTP socket. |
| `kMaxRequestBytes` | `server_plugin/http_server.cpp` | `8192` bytes | Maximum accepted HTTP request header size before closing the connection. |
| `kStreamChunkSize` | `server_plugin/http_server.cpp` | `65536` bytes (64 KB) | Streaming chunk size for HTTP file transfer (also used for CRC32 file hashing and WinHTTP downloads). |

---

## 7. Security, Performance & Compatibility

### 7.1 Security & Anti-Abuse Data Validation
- **Dual Path-Traversal Protection (Server & Client):**
  - **Server (`http_server.cpp` & `crc32_cache.cpp`):** Strips query strings and fragments, requires a leading `/`, and rejects (`HTTP 403`) any target containing `..`, `/`, or `\` **both before and after** `UrlDecode`. Rejects embedded NUL bytes (`%00`) during decoding. Enforces `IsSafeModelFilename` (length `1..128`, rejects control chars `< 0x20` and illegal Windows chars `: * ? " < > |`, and **strictly requires** `.dff` or `.txd` extensions). Requests not present in `Crc32Cache` receive `HTTP 404`.
  - **Client (`protocol.h`):** `ParseModelDef` validates `dffName` and `txdName` via `IsSafeAssetFilename`, ensuring a compromised server cannot write files outside `CustomVehCache`.
- **HTTP Method & Header Limits:** The embedded server accepts only `GET` and `HEAD` (returning `HTTP 405 Method Not Allowed` for all others) and caps request headers at `8192` bytes.
- **Asset Integrity Verification & Atomic Writes:** The client computes IEEE 802.3 CRC32 over each downloaded `.part` file and discards it on mismatch against the server's `dffCrc32`/`txdCrc32`, preventing corrupted assets from reaching RenderWare (note: CRC checking is intentionally bypassed when the server sends CRC32 `0`).
- **Bounds-Checked Packet Parsing:** All Packet 225 parsing on the client uses `ByteReader`, verifying remaining byte count before every `memcpy` to prevent buffer over-reads from malformed payloads.
- **Gamemode Authorization Responsibility:** Because `CustomVehServer.dll` does not process RakNet packets directly, vehicle ownership checks, `vehicleId` validation, and rate-limiting on client-originated `PKT_CLIENT_HELLO`/`PKT_CLIENT_READY` packets must be enforced inside the Gamemode.

### 7.2 Performance Impact & Desync Handling
- **Server-Side Performance:**
  - CRC32 hashing runs only during `CVehSrv_StartHttp` or `CVehSrv_RefreshCache` (reading files in 64 KB chunks) and caches results in an in-memory `std::unordered_map`, making `CVehSrv_GetFileCRC32` lookups `O(1)` with zero runtime disk I/O.
  - All HTTP socket I/O runs on dedicated background threads decoupled from the SA-MP/open.mp main tick loop.
- **Client-Side Performance:**
  - Asset downloads and CRC32 checks run completely on the WinHTTP background worker thread so players experience no UI/FPS freezes upon joining.
  - `CustomVehCache` eliminates re-downloading unchanged assets on subsequent logins.
  - All GTA SA / RenderWare memory mutations execute strictly on the main game thread via mutex-protected queues (`incomingPackets_`, `pendingSwaps_`, `g_chatQueue`) swapped in constant time to avoid race conditions and maintain smooth frame times.
- **Synchronization & Anti-Desync Design:**
  - **Consistent Vanilla Base Entities Across the Network:** SA-MP/open.mp continues synchronizing position, rotation, damage, colors, and handling via vanilla `baseModelId` (`400–611`). During live swaps, the client preserves `m_pHandlingData` and all 4 vehicle colors.
  - **Stream-In / Stream-Out Persistence:** `vehicleAssignments_` retains every `vehicleId -> customModelId` binding across the session. Whether a vehicle is already streamed, streams in later via `HookedVehiclePoolCreate`, or completes loading after a download batch (`ReapplyStreamedVehicles`), the custom model is applied consistently.
  - **Mismatch & Crash Prevention:** Swaps are refused if the target `m_nVehicleType` differs from the vehicle's active subclass (preventing `CAutomobile` vs. `CBike`/`CBoat` layout mismatches). Critical engine calls are wrapped in SEH (`__try/__except`) and backed by the VEH crash logger.

### 7.3 Compatibility Matrix

#### SA-MP Client Versions (`samp.dll`)
| `samp.dll` Version | PE Entry Point | RakHook (Packet 225) | In-Game Chat | `CVehiclePool` Hooks & Live Swap | Support Status |
| :--- | :---: | :---: | :---: | :---: | :--- |
| **SA-MP 0.3.7-R1** | `0x31DF13` | Supported | Supported | Supported | **Full** |
| **SA-MP 0.3.7-R3-1** | `0xCC4D0` | Supported | Supported | Supported | **Full** |
| **SA-MP 0.3.7-R4** | `0xCBCB0` | Supported | No (`offset=0`) | No (`offset=0`) | **Partial** *(pool hooks disabled)* |
| **SA-MP 0.3.7-R5 / R5-1** | `0xCBC90` | Supported *(custom entry)* | Supported | Supported | **Full** |
| **SA-MP 0.3.DL-R1** | `0xFDB60` | Supported *(offset fix `0x2C`)* | Supported | Supported | **Full** |

#### Environment & Ecosystem Compatibility
- **Game Engine:** GTA San Andreas **1.0 US** (x86).
- **Server Host:** SA-MP Server & open.mp Server on **Windows 32-bit (x86)** (Legacy Plugin ABI).
- **OMP-CEF:** **Fully Compatible** — operates on Packet ID `225` (leaves Packet `220` untouched) and never hooks `WndProc`, DirectX `Present/Reset`, or `ImGui`.
- **Fastman92 Limit Adjuster (FLA):** **Compatible** — dynamically resolves relocated `CModelInfo::ms_modelInfoPtrs` (`0x40CD67`) and `CStreaming::ms_aInfoForModel` (`0x408B25`) pointers while enforcing a safe internal slot ceiling under `20000`.

---

## 8. Current Limitations & Development Roadmap

### 8.1 Current Technical Limitations (Code Audit Findings)
1. **Windows x86 Only (Client & Server):** `CustomVehServer.dll` currently targets **Windows 32-bit** exclusively (no Linux `.so` build yet due to Winsock2 and Win32 API dependencies).
2. **GTA SA 1.0 US Hardcoded Addresses:** All GTA SA engine addresses and struct layouts in `vehicle_loader.cpp` and `samp_compat.cpp` are specific to the GTA SA 1.0 US executable.
3. **Partial `SA-MP 0.3.7-R4` Support:** `CChat` and `CVehiclePool` offsets for `0.3.7-R4` are currently `0` in `samp_compat.cpp`, leaving `HasFullPoolSupport()` disabled on that version.
4. **Pawn `.inc` Package & Gamemode Bridge Not Yet Bundled:** This repository contains only the C++ source code for `CustomVehClient` and `CustomVehServer`; a packaged `customveh.inc` and full Gamemode Packet 225 script must be provided separately (`[To Be Completed]`).
5. **Embedded HTTP Server Concurrency & TLS:**
   - `EmbeddedHttpServer` spawns a detached thread per connection (`std::thread::detach`) without a bounded worker pool or per-IP rate-limiting. For very high player counts experiencing join spikes, using an external CDN or reverse proxy via `baseUrl` is strongly recommended.
   - The embedded server speaks plain HTTP (non-TLS); HTTPS is supported by the WinHTTP client when pointed at an external HTTPS server/CDN.
6. **Flat Mods Directory Requirement:** `Crc32Cache::Refresh` scans non-recursively and the HTTP server rejects `/` in filenames, so all `.dff`/`.txd` files must reside directly inside a single flat `modsDir`.
7. **Vehicle Subclass & Engine Pool Constraints:**
   - Swapping requires matching `m_nVehicleType` subclasses (e.g., `CAutomobile` to `CAutomobile`, not across `CBike`/`CBoat`).
   - Total simultaneously loaded custom vehicle models are bounded by available slots in `CVehicleStructure::m_pInfoPool` (preserving at least `4` headroom slots).
8. **No Automatic Cache Pruning or External Config Files:** Obsolete assets removed from the server are not automatically deleted from `<GTA_SA_DIR>\CustomVehCache\`, and external `.ini`/`.json` configuration files are not yet implemented (`[To Be Completed]`).

### 8.2 Future Development Roadmap (Proposal Discussion Points)
| Phase | Development Focus | Value for Server & Developers |
| :--- | :--- | :--- |
| **Phase 1 — Gamemode Integration** | Deliver an official `customveh.inc` include and drop-in Packet 225 bridge module (supporting both *Pawn.RakNet* and native *open.mp*). | Accelerates Gamemode adoption without requiring manual binary BitStream serialization. |
| **Phase 2 — Server Infrastructure** | Port `CustomVehServer` to **Linux (x86 `.so`)** and/or a native **open.mp C++ SDK component** (handling Packet 225 directly in C++). | Enables native Linux VPS production deployments and removes third-party RakNet bridge dependencies. |
| **Phase 3 — HTTP Scalability & Hardening** | Add a bounded thread pool, per-IP connection throttling / rate-limiting, and HTTP `Range`/resume support to `EmbeddedHttpServer`. | Improves resilience against mass-download spikes and HTTP abuse. |
| **Phase 4 — Client Compatibility & Maintenance** | Complete `SA-MP 0.3.7-R4` offset tables, add automatic `CustomVehCache` garbage collection, and introduce optional external configuration files. | Broadens client compatibility and keeps player disk usage clean over long server lifecycles. |
| **Phase 5 — Gameplay Feature Expansion** | Explore per-model custom handling synchronization, extended vehicle metadata (e.g., custom HUD names/tuning compatibility), and a download progress UI. | Deepens roleplay and freeroam customization beyond visual model replacement. |

---

## 9. Supporting Information (`[To Be Completed]`)
The following proposal items remain outside this repository and should be finalized for the target deployment:
- **Project Identity & Delivery Schedule:** Target server name, technical owner/point of contact, and implementation timeline `[To Be Completed]`.
- **Packaged Pawn Include & Gamemode Integration:** Standalone `customveh.inc` package and production Packet 225 integration with the target server's Gamemode framework `[To Be Completed]`.
- **Client Distribution & Launcher Packaging:** Packaging and deployment workflow for distributing `CustomVehClient.asi` and the ASI Loader via the server's official launcher or installer `[To Be Completed]`.

---

## 10. License & Copyright

**Proprietary License — All Rights Reserved**

- **Project:** `CustomVehClient & CustomVehServer`
- **Copyright:** `Copyright (c) 2026 ScsRoy. All Rights Reserved.`
- **Full License Text:** See [LICENSE](./LICENSE)

This software and its associated source code, documentation, and binary files are the **proprietary and confidential property of ScsRoy**.

Unauthorized copying, modification, distribution, sublicensing, reverse engineering, or use of this software, via any medium, is strictly prohibited without prior express written permission from **ScsRoy**.

> THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
