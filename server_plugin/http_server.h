/*
 * Project: CustomVehClient & CustomVehServer
 * Copyright (c) 2026 ScsRoy. All Rights Reserved.
 * Proprietary and Confidential. Unauthorized copying is strictly prohibited.
 */

#pragma once

#include "crc32_cache.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <thread>

namespace customveh_srv {

class EmbeddedHttpServer {
public:
    explicit EmbeddedHttpServer(Crc32Cache& cache);
    ~EmbeddedHttpServer();

    EmbeddedHttpServer(const EmbeddedHttpServer&) = delete;
    EmbeddedHttpServer& operator=(const EmbeddedHttpServer&) = delete;

    // Starts TCP HTTP server on 0.0.0.0:<port>. If already running on the same port, keeps socket alive.
    bool Start(const std::filesystem::path& modsDir, uint16_t port);

    // Gracefully stops listener thread, closes socket, and waits for active workers to finish.
    void Stop();

    [[nodiscard]] bool     IsRunning() const noexcept;
    [[nodiscard]] uint16_t GetPort() const noexcept;

private:
    void AcceptLoop();
    void HandleClientSocket(uintptr_t sockHandle);

    Crc32Cache&           cache_;
    std::mutex            lifecycleMutex_;
    std::filesystem::path modsDir_;
    std::thread           acceptThread_;
    uintptr_t             listenSocket_ = static_cast<uintptr_t>(~0u);
    std::atomic<bool>     running_{false};
    std::atomic<bool>     stopRequested_{false};
    std::atomic<uint16_t> port_{0};
    bool                  wsaInitialized_ = false;

    std::mutex              workersMutex_;
    std::condition_variable workersCv_;
    int                     activeWorkers_ = 0;
};

} // namespace customveh_srv
