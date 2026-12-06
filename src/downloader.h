/*
 * Project: CustomVehClient & CustomVehServer
 * Copyright (c) 2026 ScsRoy. All Rights Reserved.
 * Proprietary and Confidential. Unauthorized copying is strictly prohibited.
 */

#pragma once

#include "protocol.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace customveh {

struct ReadyModelAsset {
    proto::ModelDef       def;
    std::filesystem::path dffPath;
    std::filesystem::path txdPath;
    bool                  ok = false;
};

struct CompletedBatch {
    uint64_t                     batchId = 0;
    std::vector<ReadyModelAsset> models;
    uint32_t                     downloadedFiles = 0;
    uint32_t                     cachedFiles     = 0;
    uint32_t                     failedFiles     = 0;
};

class Downloader {
public:
    using StatusCallback = std::function<void(const std::string& message)>;

    Downloader() = default;
    ~Downloader();

    Downloader(const Downloader&) = delete;
    Downloader& operator=(const Downloader&) = delete;

    void Init(const std::filesystem::path& gtaDir, StatusCallback statusCb);
    void Shutdown();

    // Cancels any running batch and starts downloading the provided model list in a worker thread.
    void StartBatch(const std::string& baseUrl, std::vector<proto::ModelDef> models);

    // Cancels active download batch (e.g. on disconnect or new SYNC_START).
    void CancelCurrentBatch();

    // Called strictly on the main game thread to retrieve a finished batch ready for RenderWare loading.
    bool PollCompletedBatch(CompletedBatch& outBatch);

    [[nodiscard]] const std::filesystem::path& CacheDir() const noexcept {
        return cacheDir_;
    }

private:
    void WorkerFunc(uint64_t batchId, std::string baseUrl, std::vector<proto::ModelDef> models);
    bool EnsureFileCached(
        const std::string& baseUrl,
        const std::string& fileName,
        uint32_t expectedCrc,
        std::filesystem::path& outLocalPath,
        bool& outWasCached
    );
    bool DownloadHttpFile(const std::string& url, const std::filesystem::path& destPath);
    void EmitStatus(const std::string& msg);

    std::filesystem::path cacheDir_;
    StatusCallback        statusCb_;

    std::mutex            workerMutex_;
    std::thread           workerThread_;
    std::atomic<bool>     cancelFlag_{false};
    std::atomic<uint64_t> activeBatchId_{0};

    std::mutex            completedMutex_;
    bool                  hasCompletedBatch_ = false;
    CompletedBatch        completedBatch_;
};

} // namespace customveh
