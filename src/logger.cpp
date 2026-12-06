/*
 * Project: CustomVehClient & CustomVehServer
 * Copyright (c) 2026 ScsRoy. All Rights Reserved.
 * Proprietary and Confidential. Unauthorized copying is strictly prohibited.
 */

#include "logger.h"

#include <Windows.h>

#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>

namespace customveh {

namespace {

std::mutex        g_logMutex;
std::ofstream     g_logFile;
bool              g_initialized = false;
PVOID             g_vehHandle   = nullptr;
std::atomic<bool> g_inCrashLog{false};

// Keep a copy of the log path in a fixed buffer so the VEH can write directly without heap allocations.
wchar_t g_logPathBuf[MAX_PATH]{};

const char* LevelToString(LogLevel level) noexcept {
    switch (level) {
    case LogLevel::Info:  return "INFO";
    case LogLevel::Warn:  return "WARN";
    case LogLevel::Error: return "ERROR";
    default:              return "LOG";
    }
}

void WriteRawCrashLine(const char* text) noexcept {
    if (!text || g_logPathBuf[0] == L'\0') {
        return;
    }

    // Try non-blocking lock on the normal stream first; fall back to direct Win32 append if contended.
    if (g_logMutex.try_lock()) {
        if (g_initialized && g_logFile.is_open()) {
            g_logFile << text;
            g_logFile.flush();
            g_logMutex.unlock();
            return;
        }
        g_logMutex.unlock();
    }

    HANDLE hFile = CreateFileW(
        g_logPathBuf,
        FILE_APPEND_DATA,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr
    );
    if (hFile != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(hFile, text, static_cast<DWORD>(std::strlen(text)), &written, nullptr);
        CloseHandle(hFile);
    }
}

bool IsReadableMemory(uintptr_t addr, size_t size) noexcept {
    if (addr < 0x10000u) {
        return false;
    }
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(reinterpret_cast<LPCVOID>(addr), &mbi, sizeof(mbi)) == 0) {
        return false;
    }
    if (mbi.State != MEM_COMMIT) {
        return false;
    }
    if ((mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0) {
        return false;
    }
    const uintptr_t regionEnd = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    return (addr + size) <= regionEnd;
}

void ResolveModuleAtAddress(uintptr_t addr, char* outBuf, size_t outBufSize) noexcept {
    if (!outBuf || outBufSize == 0) {
        return;
    }

    if (addr == 0) {
        std::snprintf(outBuf, outBufSize, "<NULL> (0x00000000)");
        return;
    }

    HMODULE hMod = nullptr;
    if (!GetModuleHandleExA(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCSTR>(addr),
            &hMod
        ) || !hMod) {
        std::snprintf(outBuf, outBufSize, "<unknown/unmapped> (0x%08X)", static_cast<unsigned int>(addr));
        return;
    }

    char fullPath[MAX_PATH]{};
    const DWORD len = GetModuleFileNameA(hMod, fullPath, MAX_PATH);
    const char* baseName = "<unnamed>";
    if (len > 0 && len < MAX_PATH) {
        const char* slash1 = std::strrchr(fullPath, '\\');
        const char* slash2 = std::strrchr(fullPath, '/');
        const char* sep    = (slash1 && slash2) ? (slash1 > slash2 ? slash1 : slash2)
                                                : (slash1 ? slash1 : slash2);
        baseName = sep ? (sep + 1) : fullPath;
    }

    const uintptr_t modBase = reinterpret_cast<uintptr_t>(hMod);
    const uintptr_t relOff  = addr - modBase;
    std::snprintf(
        outBuf, outBufSize,
        "%s+0x%08X (base=0x%08X, abs=0x%08X)",
        baseName,
        static_cast<unsigned int>(relOff),
        static_cast<unsigned int>(modBase),
        static_cast<unsigned int>(addr)
    );
}

const char* AccessOpName(ULONG_PTR op) noexcept {
    switch (op) {
    case 0:  return "READ";
    case 1:  return "WRITE";
    case 8:  return "DEP/EXEC";
    default: return "UNKNOWN";
    }
}

LONG CALLBACK CrashVectoredHandler(PEXCEPTION_POINTERS ep) noexcept {
    if (!ep || !ep->ExceptionRecord) {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    // Only capture fatal access violations; ignore C++ EH, debug, or benign exceptions.
    if (ep->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    // Guard against re-entrancy inside the crash logger itself.
    if (g_inCrashLog.exchange(true, std::memory_order_acq_rel)) {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    SYSTEMTIME st{};
    GetLocalTime(&st);

    const uintptr_t faultIp = reinterpret_cast<uintptr_t>(ep->ExceptionRecord->ExceptionAddress);
    const ULONG_PTR accessOp = (ep->ExceptionRecord->NumberParameters >= 1)
                                   ? ep->ExceptionRecord->ExceptionInformation[0]
                                   : static_cast<ULONG_PTR>(-1);
    const uintptr_t targetAddr = (ep->ExceptionRecord->NumberParameters >= 2)
                                     ? static_cast<uintptr_t>(ep->ExceptionRecord->ExceptionInformation[1])
                                     : 0u;

    char ipModule[256]{};
    ResolveModuleAtAddress(faultIp, ipModule, sizeof(ipModule));

    // Also resolve top-of-stack return address when available (vital when EIP == 0x00000000).
    char retModule[256] = "<unavailable>";
    uintptr_t retAddr   = 0;
    if (ep->ContextRecord) {
        const uintptr_t esp = static_cast<uintptr_t>(ep->ContextRecord->Esp);
        if (IsReadableMemory(esp, sizeof(uintptr_t))) {
            retAddr = *reinterpret_cast<const uintptr_t*>(esp);
            ResolveModuleAtAddress(retAddr, retModule, sizeof(retModule));
        }
    }

    int32_t gtaState = -1;
    if (IsReadableMemory(0xC8D4C0u, sizeof(int32_t))) {
        gtaState = *reinterpret_cast<const volatile int32_t*>(0xC8D4C0u);
    }

    // Dump 16 bytes of machine code around EIP (EIP-8 .. EIP+8), guarded by VirtualQuery.
    char eipBytesBuf[128] = "<unreadable>";
    if (faultIp >= 8u && IsReadableMemory(faultIp - 8u, 16u)) {
        const auto* code = reinterpret_cast<const uint8_t*>(faultIp - 8u);
        std::snprintf(
            eipBytesBuf, sizeof(eipBytesBuf),
            "%02X %02X %02X %02X %02X %02X %02X %02X | [%02X] %02X %02X %02X %02X %02X %02X %02X",
            code[0], code[1], code[2], code[3], code[4], code[5], code[6], code[7],
            code[8], code[9], code[10], code[11], code[12], code[13], code[14], code[15]
        );
    } else if (IsReadableMemory(faultIp, 16u)) {
        const auto* code = reinterpret_cast<const uint8_t*>(faultIp);
        std::snprintf(
            eipBytesBuf, sizeof(eipBytesBuf),
            "[%02X] %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X",
            code[0], code[1], code[2], code[3], code[4], code[5], code[6], code[7],
            code[8], code[9], code[10], code[11], code[12], code[13], code[14], code[15]
        );
    }

    char out[1792]{};
    if (ep->ContextRecord) {
        const CONTEXT& c = *ep->ContextRecord;
        std::snprintf(
            out, sizeof(out),
            "[%04u-%02u-%02u %02u:%02u:%02u.%03u] [CRASH-DIAG] EXCEPTION_ACCESS_VIOLATION (%s at 0x%08X) | TID=%lu | gGameState=%d\n"
            "  Module/IP : %s\n"
            "  EIP Bytes : %s\n"
            "  StackRet  : %s\n"
            "  Registers : EAX=0x%08lX EBX=0x%08lX ECX=0x%08lX EDX=0x%08lX ESI=0x%08lX EDI=0x%08lX EBP=0x%08lX ESP=0x%08lX EIP=0x%08lX\n",
            st.wYear, st.wMonth, st.wDay,
            st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
            AccessOpName(accessOp),
            static_cast<unsigned int>(targetAddr),
            GetCurrentThreadId(),
            static_cast<int>(gtaState),
            ipModule,
            eipBytesBuf,
            retModule,
            c.Eax, c.Ebx, c.Ecx, c.Edx, c.Esi, c.Edi, c.Ebp, c.Esp, c.Eip
        );
    } else {
        std::snprintf(
            out, sizeof(out),
            "[%04u-%02u-%02u %02u:%02u:%02u.%03u] [CRASH-DIAG] EXCEPTION_ACCESS_VIOLATION (%s at 0x%08X) | TID=%lu | gGameState=%d\n"
            "  Module/IP : %s\n"
            "  EIP Bytes : %s\n",
            st.wYear, st.wMonth, st.wDay,
            st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
            AccessOpName(accessOp),
            static_cast<unsigned int>(targetAddr),
            GetCurrentThreadId(),
            static_cast<int>(gtaState),
            ipModule,
            eipBytesBuf
        );
    }

    WriteRawCrashLine(out);

    g_inCrashLog.store(false, std::memory_order_release);
    // Always continue search so SA-MP's own crash handler and SEH __except blocks run normally.
    return EXCEPTION_CONTINUE_SEARCH;
}

void WriteLogV(LogLevel level, const char* fmt, va_list args) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (!g_initialized || !g_logFile.is_open()) {
        return;
    }

    SYSTEMTIME st{};
    GetLocalTime(&st);

    char msgBuf[2048];
    std::vsnprintf(msgBuf, sizeof(msgBuf), fmt, args);

    char headerBuf[64];
    std::snprintf(
        headerBuf, sizeof(headerBuf),
        "[%04u-%02u-%02u %02u:%02u:%02u.%03u] [%s] ",
        st.wYear, st.wMonth, st.wDay,
        st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
        LevelToString(level)
    );

    g_logFile << headerBuf << msgBuf << '\n';
    g_logFile.flush();
}

} // namespace

std::filesystem::path Logger::GetGtaDirectory() {
    wchar_t exePath[MAX_PATH]{};
    const DWORD len = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return std::filesystem::current_path();
    }
    return std::filesystem::path(exePath).parent_path();
}

void Logger::Init(const std::filesystem::path& gtaDir) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (g_initialized) {
        return;
    }

    const auto logPath  = gtaDir / L"CustomVehClient.log";
    const auto widePath = logPath.wstring();
    if (widePath.size() < MAX_PATH) {
        std::wmemcpy(g_logPathBuf, widePath.c_str(), widePath.size() + 1);
    }

    g_logFile.open(logPath, std::ios::out | std::ios::trunc);
    g_initialized = g_logFile.is_open();

    if (g_initialized) {
        SYSTEMTIME st{};
        GetLocalTime(&st);
        char header[128];
        std::snprintf(
            header, sizeof(header),
            "=== CustomVehClient.asi Log Started (%04u-%02u-%02u %02u:%02u:%02u) ===\n",
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond
        );
        g_logFile << header;
        g_logFile.flush();
    }
}

void Logger::InstallCrashDiagnostics() {
    if (!g_vehHandle) {
        g_vehHandle = AddVectoredExceptionHandler(1, &CrashVectoredHandler);
        Info("Crash diagnostics VEH installed (handle=%p)", g_vehHandle);
    }
}

void Logger::RemoveCrashDiagnostics() {
    if (g_vehHandle) {
        RemoveVectoredExceptionHandler(g_vehHandle);
        g_vehHandle = nullptr;
    }
}

void Logger::Shutdown() {
    RemoveCrashDiagnostics();
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (g_initialized && g_logFile.is_open()) {
        g_logFile << "=== CustomVehClient.asi Log Closed ===\n";
        g_logFile.flush();
        g_logFile.close();
    }
    g_initialized = false;
}

void Logger::Log(LogLevel level, const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    WriteLogV(level, fmt, args);
    va_end(args);
}

void Logger::Info(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    WriteLogV(LogLevel::Info, fmt, args);
    va_end(args);
}

void Logger::Warn(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    WriteLogV(LogLevel::Warn, fmt, args);
    va_end(args);
}

void Logger::Error(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    WriteLogV(LogLevel::Error, fmt, args);
    va_end(args);
}

} // namespace customveh
