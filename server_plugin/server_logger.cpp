/*
 * Project: CustomVehClient & CustomVehServer
 * Copyright (c) 2026 ScsRoy. All Rights Reserved.
 * Proprietary and Confidential. Unauthorized copying is strictly prohibited.
 */

#include "server_logger.h"

#include <Windows.h>

#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <mutex>

namespace customveh_srv {

namespace {

std::mutex    g_logMutex;
std::ofstream g_logFile;
LogPrintfFn   g_logprintf   = nullptr;
bool          g_initialized = false;

void LogInternal(const char* level, bool toConsole, const char* fmt, va_list args) {
    std::lock_guard<std::mutex> lock(g_logMutex);

    char msgBuf[2048]{};
    std::vsnprintf(msgBuf, sizeof(msgBuf), fmt, args);

    if (toConsole && g_logprintf) {
        g_logprintf("[CustomVehServer] [%s] %s", level, msgBuf);
    }

    if (g_initialized && g_logFile.is_open()) {
        SYSTEMTIME st{};
        GetLocalTime(&st);

        char headerBuf[64]{};
        std::snprintf(
            headerBuf, sizeof(headerBuf),
            "[%04u-%02u-%02u %02u:%02u:%02u.%03u] [%s] ",
            st.wYear, st.wMonth, st.wDay,
            st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
            level
        );

        g_logFile << headerBuf << msgBuf << '\n';
        g_logFile.flush();
    }
}

} // namespace

void ServerLogger::Init(LogPrintfFn logprintfFn) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    g_logprintf = logprintfFn;
    if (g_initialized) {
        return;
    }

    g_logFile.open("CustomVehServer.log", std::ios::out | std::ios::trunc);
    g_initialized = g_logFile.is_open();

    if (g_initialized) {
        SYSTEMTIME st{};
        GetLocalTime(&st);
        char header[128]{};
        std::snprintf(
            header, sizeof(header),
            "=== CustomVehServer.dll Log Started (%04u-%02u-%02u %02u:%02u:%02u) ===\n",
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond
        );
        g_logFile << header;
        g_logFile.flush();
    }
}

void ServerLogger::Shutdown() {
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (g_initialized && g_logFile.is_open()) {
        g_logFile << "=== CustomVehServer.dll Log Closed ===\n";
        g_logFile.flush();
        g_logFile.close();
    }
    g_initialized = false;
    g_logprintf   = nullptr;
}

void ServerLogger::Info(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    LogInternal("INFO", true, fmt, args);
    va_end(args);
}

void ServerLogger::Warn(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    LogInternal("WARN", true, fmt, args);
    va_end(args);
}

void ServerLogger::Error(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    LogInternal("ERROR", true, fmt, args);
    va_end(args);
}

void ServerLogger::FileInfo(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    LogInternal("INFO", false, fmt, args);
    va_end(args);
}

void ServerLogger::FileWarn(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    LogInternal("WARN", false, fmt, args);
    va_end(args);
}

} // namespace customveh_srv
