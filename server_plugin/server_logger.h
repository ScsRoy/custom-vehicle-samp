/*
 * Project: CustomVehClient & CustomVehServer
 * Copyright (c) 2026 ScsRoy. All Rights Reserved.
 * Proprietary and Confidential. Unauthorized copying is strictly prohibited.
 */

#pragma once

namespace customveh_srv {

using LogPrintfFn = void (*)(const char* format, ...);

class ServerLogger {
public:
    static void Init(LogPrintfFn logprintfFn);
    static void Shutdown();

    // Logs to both CustomVehServer.log and server console (logprintf).
    static void Info(const char* fmt, ...);
    static void Warn(const char* fmt, ...);
    static void Error(const char* fmt, ...);

    // Logs only to CustomVehServer.log (high-frequency / worker thread events).
    static void FileInfo(const char* fmt, ...);
    static void FileWarn(const char* fmt, ...);
};

} // namespace customveh_srv
