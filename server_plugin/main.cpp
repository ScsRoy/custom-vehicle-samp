/*
 * Project: CustomVehClient & CustomVehServer
 * Copyright (c) 2026 ScsRoy. All Rights Reserved.
 * Proprietary and Confidential. Unauthorized copying is strictly prohibited.
 */

#include "crc32_cache.h"
#include "http_server.h"
#include "server_logger.h"

#include <plugin.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

extern void* pAMXFunctions;

namespace {

using logprintf_t = void (*)(const char* format, ...);
logprintf_t logprintf = nullptr;

customveh_srv::Crc32Cache         g_crcCache;
customveh_srv::EmbeddedHttpServer g_httpServer(g_crcCache);

bool ReadAmxString(AMX* amx, cell paramAddr, std::string& out) {
    out.clear();
    cell* physAddr = nullptr;
    if (amx_GetAddr(amx, paramAddr, &physAddr) != AMX_ERR_NONE || !physAddr) {
        return false;
    }

    int len = 0;
    if (amx_StrLen(physAddr, &len) != AMX_ERR_NONE || len < 0) {
        return false;
    }

    if (len == 0) {
        return true;
    }

    std::vector<char> buf(static_cast<size_t>(len) + 1, '\0');
    if (amx_GetString(buf.data(), physAddr, 0, buf.size()) != AMX_ERR_NONE) {
        return false;
    }
    out.assign(buf.data());
    return true;
}

// native CVehSrv_StartHttp(const modsDir[], port = 7777);
cell AMX_NATIVE_CALL n_CVehSrv_StartHttp(AMX* amx, cell* params) {
    if (!params || params[0] < static_cast<cell>(sizeof(cell))) {
        customveh_srv::ServerLogger::Error("CVehSrv_StartHttp: missing modsDir argument");
        return 0;
    }

    std::string modsDirStr;
    if (!ReadAmxString(amx, params[1], modsDirStr) || modsDirStr.empty()) {
        customveh_srv::ServerLogger::Error("CVehSrv_StartHttp: invalid or empty modsDir");
        return 0;
    }

    int32_t port = 7777;
    if (params[0] >= static_cast<cell>(2 * sizeof(cell))) {
        port = static_cast<int32_t>(params[2]);
    }
    if (port <= 0 || port > 65535) {
        customveh_srv::ServerLogger::Error("CVehSrv_StartHttp: invalid port %d (expected 1..65535)", port);
        return 0;
    }

    const std::filesystem::path modsDir(modsDirStr);
    g_crcCache.Refresh(modsDir);

    const bool started = g_httpServer.Start(modsDir, static_cast<uint16_t>(port));
    return started ? 1 : 0;
}

// native CVehSrv_StopHttp();
cell AMX_NATIVE_CALL n_CVehSrv_StopHttp(AMX* /*amx*/, cell* /*params*/) {
    g_httpServer.Stop();
    return 1;
}

// native CVehSrv_RefreshCache();
cell AMX_NATIVE_CALL n_CVehSrv_RefreshCache(AMX* /*amx*/, cell* /*params*/) {
    const auto modsDir = g_crcCache.GetModsDir();
    if (modsDir.empty()) {
        customveh_srv::ServerLogger::Warn("CVehSrv_RefreshCache: called before CVehSrv_StartHttp (modsDir not set)");
        return 0;
    }
    return static_cast<cell>(g_crcCache.Refresh(modsDir));
}

// native CVehSrv_GetFileCRC32(const filename[], &crc32);
cell AMX_NATIVE_CALL n_CVehSrv_GetFileCRC32(AMX* amx, cell* params) {
    if (!params || params[0] < static_cast<cell>(2 * sizeof(cell))) {
        return 0;
    }

    std::string filename;
    if (!ReadAmxString(amx, params[1], filename) || filename.empty()) {
        return 0;
    }

    cell* outCrcAddr = nullptr;
    if (amx_GetAddr(amx, params[2], &outCrcAddr) != AMX_ERR_NONE || !outCrcAddr) {
        return 0;
    }

    uint32_t crc = 0;
    if (!g_crcCache.GetCrc32(filename, crc)) {
        return 0;
    }

    *outCrcAddr = static_cast<cell>(crc);
    return 1;
}

const AMX_NATIVE_INFO PluginNatives[] = {
    {"CVehSrv_StartHttp",    n_CVehSrv_StartHttp},
    {"CVehSrv_StopHttp",     n_CVehSrv_StopHttp},
    {"CVehSrv_RefreshCache", n_CVehSrv_RefreshCache},
    {"CVehSrv_GetFileCRC32", n_CVehSrv_GetFileCRC32},
    {nullptr,                nullptr}
};

} // namespace

PLUGIN_EXPORT unsigned int PLUGIN_CALL Supports() {
    return SUPPORTS_VERSION | SUPPORTS_AMX_NATIVES;
}

PLUGIN_EXPORT bool PLUGIN_CALL Load(void** ppData) {
    if (!ppData) {
        return false;
    }
    pAMXFunctions = ppData[PLUGIN_DATA_AMX_EXPORTS];
    logprintf     = reinterpret_cast<logprintf_t>(ppData[PLUGIN_DATA_LOGPRINTF]);

    customveh_srv::ServerLogger::Init(logprintf);
    if (logprintf) {
        logprintf("[CustomVehServer] Plugin loaded.");
    }
    customveh_srv::ServerLogger::FileInfo("Plugin loaded (Win32 x86, pAMXFunctions=%p)", pAMXFunctions);
    return true;
}

PLUGIN_EXPORT void PLUGIN_CALL Unload() {
    g_httpServer.Stop();
    customveh_srv::ServerLogger::Info("Plugin unloaded cleanly.");
    customveh_srv::ServerLogger::Shutdown();
    logprintf = nullptr;
}

PLUGIN_EXPORT int PLUGIN_CALL AmxLoad(AMX* amx) {
    if (!amx || !pAMXFunctions) {
        if (logprintf) {
            logprintf("[CustomVehServer] AmxLoad failed: null AMX or pAMXFunctions.");
        }
        return AMX_ERR_PARAMS;
    }

    const int result = amx_Register(amx, PluginNatives, -1);
    if (logprintf) {
        logprintf("[CustomVehServer] Registered 4 AMX natives.");
    }
    customveh_srv::ServerLogger::FileInfo("AmxLoad(%p): amx_Register returned %d", static_cast<void*>(amx), result);
    return result;
}

PLUGIN_EXPORT int PLUGIN_CALL AmxUnload(AMX* /*amx*/) {
    return AMX_ERR_NONE;
}
