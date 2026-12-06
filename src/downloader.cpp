/*
 * Project: CustomVehClient & CustomVehServer
 * Copyright (c) 2026 ScsRoy. All Rights Reserved.
 * Proprietary and Confidential. Unauthorized copying is strictly prohibited.
 */

#include "downloader.h"

#include "crc32.h"
#include "logger.h"

#include <Windows.h>
#include <winhttp.h>

#include <cstdio>
#include <fstream>
#include <vector>

namespace customveh {

namespace {

std::wstring Utf8ToWide(const std::string& str) {
    if (str.empty()) {
        return {};
    }
    const int needed = MultiByteToWideChar(CP_UTF8, 0, str.data(), static_cast<int>(str.size()), nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring wide(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, str.data(), static_cast<int>(str.size()), wide.data(), needed);
    return wide;
}

std::string JoinUrl(const std::string& baseUrl, const std::string& fileName) {
    if (baseUrl.empty()) {
        return fileName;
    }
    if (baseUrl.back() == '/') {
        return baseUrl + fileName;
    }
    return baseUrl + "/" + fileName;
}

} // namespace

Downloader::~Downloader() {
    Shutdown();
}

void Downloader::Init(const std::filesystem::path& gtaDir, StatusCallback statusCb) {
    cacheDir_ = gtaDir / L"CustomVehCache";
    statusCb_ = std::move(statusCb);

    std::error_code ec;
    std::filesystem::create_directories(cacheDir_, ec);
    if (ec) {
        Logger::Error("Downloader: failed to create cache directory '%s': %s",
                      cacheDir_.string().c_str(), ec.message().c_str());
    } else {
        Logger::Info("Downloader: cache directory ready at '%s'", cacheDir_.string().c_str());
    }
}

void Downloader::Shutdown() {
    CancelCurrentBatch();
}

void Downloader::CancelCurrentBatch() {
    std::lock_guard<std::mutex> lock(workerMutex_);
    cancelFlag_.store(true, std::memory_order_release);
    if (workerThread_.joinable()) {
        workerThread_.join();
    }
    cancelFlag_.store(false, std::memory_order_release);

    std::lock_guard<std::mutex> completedLock(completedMutex_);
    hasCompletedBatch_ = false;
    completedBatch_    = {};
}

void Downloader::StartBatch(const std::string& baseUrl, std::vector<proto::ModelDef> models) {
    CancelCurrentBatch();

    std::lock_guard<std::mutex> lock(workerMutex_);
    cancelFlag_.store(false, std::memory_order_release);
    const uint64_t batchId = activeBatchId_.fetch_add(1, std::memory_order_acq_rel) + 1;

    Logger::Info("Downloader: starting batch #%llu (%zu models, baseUrl='%s')",
                 static_cast<unsigned long long>(batchId), models.size(), baseUrl.c_str());

    workerThread_ = std::thread(&Downloader::WorkerFunc, this, batchId, baseUrl, std::move(models));
}

bool Downloader::PollCompletedBatch(CompletedBatch& outBatch) {
    std::lock_guard<std::mutex> lock(completedMutex_);
    if (!hasCompletedBatch_) {
        return false;
    }
    outBatch           = std::move(completedBatch_);
    completedBatch_    = {};
    hasCompletedBatch_ = false;
    return true;
}

void Downloader::EmitStatus(const std::string& msg) {
    if (statusCb_) {
        statusCb_(msg);
    }
}

void Downloader::WorkerFunc(uint64_t batchId, std::string baseUrl, std::vector<proto::ModelDef> models) {
    CompletedBatch result;
    result.batchId = batchId;
    result.models.reserve(models.size());

    if (!models.empty()) {
        char startBuf[160];
        std::snprintf(startBuf, sizeof(startBuf),
                      "[CustomVeh] Memeriksa/mengunduh %zu model kendaraan kustom...",
                      models.size());
        EmitStatus(startBuf);
    }

    for (const auto& def : models) {
        if (cancelFlag_.load(std::memory_order_acquire)) {
            Logger::Warn("Downloader: batch #%llu cancelled mid-flight",
                         static_cast<unsigned long long>(batchId));
            return;
        }

        ReadyModelAsset asset;
        asset.def = def;

        bool txdCached = false;
        bool dffCached = false;

        const bool txdOk = EnsureFileCached(baseUrl, def.txdName, def.txdCrc32, asset.txdPath, txdCached);
        if (cancelFlag_.load(std::memory_order_acquire)) {
            return;
        }

        const bool dffOk = EnsureFileCached(baseUrl, def.dffName, def.dffCrc32, asset.dffPath, dffCached);
        if (cancelFlag_.load(std::memory_order_acquire)) {
            return;
        }

        if (txdOk) {
            txdCached ? ++result.cachedFiles : ++result.downloadedFiles;
        } else {
            ++result.failedFiles;
        }

        if (dffOk) {
            dffCached ? ++result.cachedFiles : ++result.downloadedFiles;
        } else {
            ++result.failedFiles;
        }

        asset.ok = txdOk && dffOk;
        result.models.push_back(std::move(asset));
    }

    if (cancelFlag_.load(std::memory_order_acquire)) {
        return;
    }

    Logger::Info("Downloader: batch #%llu finished (downloaded=%u, cached=%u, failed=%u)",
                 static_cast<unsigned long long>(batchId),
                 result.downloadedFiles, result.cachedFiles, result.failedFiles);

    if (!models.empty()) {
        char doneBuf[192];
        if (result.failedFiles == 0) {
            std::snprintf(doneBuf, sizeof(doneBuf),
                          "[CustomVeh] Sinkronisasi aset selesai (%u diunduh, %u cache). Memuat model...",
                          result.downloadedFiles, result.cachedFiles);
        } else {
            std::snprintf(doneBuf, sizeof(doneBuf),
                          "[CustomVeh] Sinkronisasi selesai (%u diunduh, %u cache, %u gagal). Memuat model...",
                          result.downloadedFiles, result.cachedFiles, result.failedFiles);
        }
        EmitStatus(doneBuf);
    }

    {
        std::lock_guard<std::mutex> lock(completedMutex_);
        completedBatch_    = std::move(result);
        hasCompletedBatch_ = true;
    }
}

bool Downloader::EnsureFileCached(
    const std::string& baseUrl,
    const std::string& fileName,
    uint32_t expectedCrc,
    std::filesystem::path& outLocalPath,
    bool& outWasCached
) {
    outWasCached = false;
    outLocalPath = cacheDir_ / std::filesystem::path(Utf8ToWide(fileName));

    std::error_code ec;
    if (std::filesystem::exists(outLocalPath, ec) && std::filesystem::is_regular_file(outLocalPath, ec)) {
        uint32_t localCrc = 0;
        if (crc32::ComputeFile(outLocalPath, localCrc)) {
            if (expectedCrc == 0 || localCrc == expectedCrc) {
                Logger::Info("Downloader: cache HIT '%s' (CRC32=0x%08X)", fileName.c_str(), localCrc);
                outWasCached = true;
                return true;
            }
            Logger::Info("Downloader: cache STALE '%s' (local=0x%08X, expected=0x%08X) -> re-downloading",
                         fileName.c_str(), localCrc, expectedCrc);
        }
    }

    const std::string url = JoinUrl(baseUrl, fileName);
    Logger::Info("Downloader: downloading '%s' from '%s'", fileName.c_str(), url.c_str());

    const auto tempPath = outLocalPath.wstring() + L".part";
    if (!DownloadHttpFile(url, tempPath)) {
        std::filesystem::remove(tempPath, ec);
        return false;
    }

    if (expectedCrc != 0) {
        uint32_t downloadedCrc = 0;
        if (!crc32::ComputeFile(tempPath, downloadedCrc) || downloadedCrc != expectedCrc) {
            Logger::Error("Downloader: CRC32 mismatch for '%s' (got=0x%08X, expected=0x%08X)",
                          fileName.c_str(), downloadedCrc, expectedCrc);
            std::filesystem::remove(tempPath, ec);
            return false;
        }
    }

    std::filesystem::remove(outLocalPath, ec);
    ec.clear();
    std::filesystem::rename(tempPath, outLocalPath, ec);
    if (ec) {
        Logger::Error("Downloader: failed to finalize '%s': %s", fileName.c_str(), ec.message().c_str());
        std::filesystem::remove(tempPath, ec);
        return false;
    }

    Logger::Info("Downloader: saved '%s' (CRC32=0x%08X)", fileName.c_str(), expectedCrc);
    return true;
}

bool Downloader::DownloadHttpFile(const std::string& url, const std::filesystem::path& destPath) {
    const std::wstring wUrl = Utf8ToWide(url);
    if (wUrl.empty()) {
        Logger::Error("Downloader: empty or invalid UTF-8 URL");
        return false;
    }

    URL_COMPONENTS uc{};
    uc.dwStructSize      = sizeof(uc);
    uc.dwSchemeLength    = static_cast<DWORD>(-1);
    uc.dwHostNameLength  = static_cast<DWORD>(-1);
    uc.dwUrlPathLength   = static_cast<DWORD>(-1);
    uc.dwExtraInfoLength = static_cast<DWORD>(-1);

    if (!WinHttpCrackUrl(wUrl.c_str(), static_cast<DWORD>(wUrl.size()), 0, &uc)) {
        Logger::Error("Downloader: WinHttpCrackUrl failed for '%s' (err=%lu)", url.c_str(), GetLastError());
        return false;
    }

    const std::wstring host(uc.lpszHostName, uc.dwHostNameLength);
    std::wstring pathAndQuery;
    if (uc.dwUrlPathLength > 0) {
        pathAndQuery.assign(uc.lpszUrlPath, uc.dwUrlPathLength);
    } else {
        pathAndQuery = L"/";
    }
    if (uc.dwExtraInfoLength > 0) {
        pathAndQuery.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
    }

    const bool isHttps = (uc.nScheme == INTERNET_SCHEME_HTTPS);

    HINTERNET hSession = WinHttpOpen(
        L"CustomVehClient/1.0",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0
    );
    if (!hSession) {
        // Fallback for older Win7 configurations where AUTOMATIC_PROXY might not be supported.
        hSession = WinHttpOpen(
            L"CustomVehClient/1.0",
            WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
            WINHTTP_NO_PROXY_NAME,
            WINHTTP_NO_PROXY_BYPASS,
            0
        );
    }
    if (!hSession) {
        Logger::Error("Downloader: WinHttpOpen failed (err=%lu)", GetLastError());
        return false;
    }

    WinHttpSetTimeouts(hSession, 10000, 10000, 15000, 30000);

    HINTERNET hConnect = WinHttpConnect(hSession, host.c_str(), uc.nPort, 0);
    if (!hConnect) {
        Logger::Error("Downloader: WinHttpConnect failed for '%s' (err=%lu)", url.c_str(), GetLastError());
        WinHttpCloseHandle(hSession);
        return false;
    }

    const DWORD requestFlags = isHttps ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hRequest = WinHttpOpenRequest(
        hConnect,
        L"GET",
        pathAndQuery.c_str(),
        nullptr,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        requestFlags
    );
    if (!hRequest) {
        Logger::Error("Downloader: WinHttpOpenRequest failed for '%s' (err=%lu)", url.c_str(), GetLastError());
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return false;
    }

    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY, &redirectPolicy, sizeof(redirectPolicy));

    bool ok = false;
    do {
        if (!WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                                WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
            Logger::Error("Downloader: WinHttpSendRequest failed for '%s' (err=%lu)", url.c_str(), GetLastError());
            break;
        }

        if (!WinHttpReceiveResponse(hRequest, nullptr)) {
            Logger::Error("Downloader: WinHttpReceiveResponse failed for '%s' (err=%lu)", url.c_str(), GetLastError());
            break;
        }

        DWORD statusCode = 0;
        DWORD statusSize = sizeof(statusCode);
        if (!WinHttpQueryHeaders(
                hRequest,
                WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                WINHTTP_HEADER_NAME_BY_INDEX,
                &statusCode,
                &statusSize,
                WINHTTP_NO_HEADER_INDEX
            )) {
            Logger::Error("Downloader: WinHttpQueryHeaders failed for '%s' (err=%lu)", url.c_str(), GetLastError());
            break;
        }

        if (statusCode != 200) {
            Logger::Error("Downloader: HTTP %lu for '%s'", statusCode, url.c_str());
            break;
        }

        std::ofstream outFile(destPath, std::ios::binary | std::ios::trunc);
        if (!outFile.is_open()) {
            Logger::Error("Downloader: cannot open temp file '%s'", destPath.string().c_str());
            break;
        }

        std::vector<char> chunk(65536);
        bool readFailed = false;
        for (;;) {
            if (cancelFlag_.load(std::memory_order_acquire)) {
                readFailed = true;
                break;
            }

            DWORD avail = 0;
            if (!WinHttpQueryDataAvailable(hRequest, &avail)) {
                Logger::Error("Downloader: WinHttpQueryDataAvailable failed (err=%lu)", GetLastError());
                readFailed = true;
                break;
            }
            if (avail == 0) {
                break;
            }

            while (avail > 0) {
                const DWORD toRead = avail < chunk.size() ? avail : static_cast<DWORD>(chunk.size());
                DWORD bytesRead = 0;
                if (!WinHttpReadData(hRequest, chunk.data(), toRead, &bytesRead)) {
                    Logger::Error("Downloader: WinHttpReadData failed (err=%lu)", GetLastError());
                    readFailed = true;
                    break;
                }
                if (bytesRead == 0) {
                    avail = 0;
                    break;
                }
                outFile.write(chunk.data(), static_cast<std::streamsize>(bytesRead));
                if (!outFile.good()) {
                    Logger::Error("Downloader: disk write error for '%s'", destPath.string().c_str());
                    readFailed = true;
                    break;
                }
                avail -= bytesRead;
            }
            if (readFailed) {
                break;
            }
        }

        outFile.close();
        ok = !readFailed;
    } while (false);

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return ok;
}

} // namespace customveh
