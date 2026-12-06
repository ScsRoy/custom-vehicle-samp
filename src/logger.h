/*
 * Project: CustomVehClient & CustomVehServer
 * Copyright (c) 2026 ScsRoy. All Rights Reserved.
 * Proprietary and Confidential. Unauthorized copying is strictly prohibited.
 */

#pragma once

#include <filesystem>

namespace customveh {

enum class LogLevel {
    Info,
    Warn,
    Error
};

class Logger {
public:
    static void Init(const std::filesystem::path& gtaDir);
    static void Shutdown();

    static void InstallCrashDiagnostics();
    static void RemoveCrashDiagnostics();

    static void Log(LogLevel level, const char* fmt, ...);
    static void Info(const char* fmt, ...);
    static void Warn(const char* fmt, ...);
    static void Error(const char* fmt, ...);

    static std::filesystem::path GetGtaDirectory();
};

} // namespace customveh
