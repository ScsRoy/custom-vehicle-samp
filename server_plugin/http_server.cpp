/*
 * Project: CustomVehClient & CustomVehServer
 * Copyright (c) 2026 ScsRoy. All Rights Reserved.
 * Proprietary and Confidential. Unauthorized copying is strictly prohibited.
 */

#include "http_server.h"

#include "server_logger.h"

#include <WinSock2.h>
#include <WS2tcpip.h>
#include <Windows.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace customveh_srv {

namespace {

constexpr DWORD  kSocketTimeoutMs = 10000;
constexpr size_t kMaxRequestBytes = 8192;
constexpr size_t kStreamChunkSize = 65536;

int HexDigitValue(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

bool UrlDecode(const std::string& input, std::string& out) {
    out.clear();
    out.reserve(input.size());
    for (size_t i = 0; i < input.size(); ++i) {
        const char ch = input[i];
        if (ch == '%') {
            if (i + 2 >= input.size()) {
                return false;
            }
            const int hi = HexDigitValue(input[i + 1]);
            const int lo = HexDigitValue(input[i + 2]);
            if (hi < 0 || lo < 0) {
                return false;
            }
            const unsigned char decoded = static_cast<unsigned char>((hi << 4) | lo);
            if (decoded == 0) {
                return false; // Reject embedded NUL
            }
            out.push_back(static_cast<char>(decoded));
            i += 2;
        } else if (ch == '+') {
            out.push_back(' ');
        } else {
            out.push_back(ch);
        }
    }
    return true;
}

bool SendAll(SOCKET s, const char* data, size_t len, const std::atomic<bool>& stopFlag) {
    size_t totalSent = 0;
    while (totalSent < len) {
        if (stopFlag.load(std::memory_order_acquire)) {
            return false;
        }
        const int sent = send(s, data + totalSent, static_cast<int>(len - totalSent), 0);
        if (sent <= 0) {
            return false;
        }
        totalSent += static_cast<size_t>(sent);
    }
    return true;
}

void SendSimpleResponse(
    SOCKET s,
    int statusCode,
    const char* reason,
    const char* body,
    bool sendBody,
    const std::atomic<bool>& stopFlag
) {
    const size_t bodyLen = body ? std::strlen(body) : 0;
    char header[512]{};
    const int hdrLen = std::snprintf(
        header, sizeof(header),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: text/plain\r\n"
        "Content-Length: %zu\r\n"
        "Connection: close\r\n"
        "\r\n",
        statusCode, reason, bodyLen
    );
    if (hdrLen > 0) {
        SendAll(s, header, static_cast<size_t>(hdrLen), stopFlag);
        if (sendBody && bodyLen > 0) {
            SendAll(s, body, bodyLen, stopFlag);
        }
    }
}

} // namespace

EmbeddedHttpServer::EmbeddedHttpServer(Crc32Cache& cache)
    : cache_(cache), listenSocket_(static_cast<uintptr_t>(INVALID_SOCKET)) {}

EmbeddedHttpServer::~EmbeddedHttpServer() {
    Stop();
}

bool EmbeddedHttpServer::IsRunning() const noexcept {
    return running_.load(std::memory_order_acquire);
}

uint16_t EmbeddedHttpServer::GetPort() const noexcept {
    return port_.load(std::memory_order_acquire);
}

bool EmbeddedHttpServer::Start(const std::filesystem::path& modsDir, uint16_t port) {
    if (port == 0) {
        ServerLogger::Error("EmbeddedHttpServer: invalid TCP port 0");
        return false;
    }

    std::lock_guard<std::mutex> lock(lifecycleMutex_);

    if (running_.load(std::memory_order_acquire)) {
        if (port_.load(std::memory_order_acquire) == port) {
            modsDir_ = modsDir;
            ServerLogger::Info("Embedded HTTP server already running on TCP 0.0.0.0:%u (no re-bind needed)",
                               static_cast<unsigned>(port));
            return true;
        }
    }

    // Release lifecycle lock if we need to stop an active server on a different port.
    if (running_.load(std::memory_order_acquire)) {
        stopRequested_.store(true, std::memory_order_release);
        if (acceptThread_.joinable()) {
            acceptThread_.join();
        }
        SOCKET ls = static_cast<SOCKET>(listenSocket_);
        if (ls != INVALID_SOCKET) {
            closesocket(ls);
            listenSocket_ = static_cast<uintptr_t>(INVALID_SOCKET);
        }
        running_.store(false, std::memory_order_release);
        port_.store(0, std::memory_order_release);
    }

    if (!wsaInitialized_) {
        WSADATA wsa{};
        const int wsaErr = WSAStartup(MAKEWORD(2, 2), &wsa);
        if (wsaErr != 0) {
            ServerLogger::Error("WSAStartup failed (err=%d)", wsaErr);
            return false;
        }
        wsaInitialized_ = true;
    }

    SOCKET ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (ls == INVALID_SOCKET) {
        ServerLogger::Error("socket() failed (WSA=%d)", WSAGetLastError());
        return false;
    }

    BOOL reuseAddr = TRUE;
    setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuseAddr), sizeof(reuseAddr));

    sockaddr_in addr{};
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port        = htons(port);

    if (bind(ls, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR) {
        const int err = WSAGetLastError();
        ServerLogger::Error("bind(0.0.0.0:%u TCP) failed (WSA=%d)", static_cast<unsigned>(port), err);
        closesocket(ls);
        return false;
    }

    if (listen(ls, SOMAXCONN) == SOCKET_ERROR) {
        const int err = WSAGetLastError();
        ServerLogger::Error("listen(TCP:%u) failed (WSA=%d)", static_cast<unsigned>(port), err);
        closesocket(ls);
        return false;
    }

    u_long nonBlocking = 1;
    if (ioctlsocket(ls, FIONBIO, &nonBlocking) == SOCKET_ERROR) {
        const int err = WSAGetLastError();
        ServerLogger::Error("ioctlsocket(FIONBIO) failed (WSA=%d)", err);
        closesocket(ls);
        return false;
    }

    modsDir_      = modsDir;
    listenSocket_ = static_cast<uintptr_t>(ls);
    stopRequested_.store(false, std::memory_order_release);
    port_.store(port, std::memory_order_release);
    running_.store(true, std::memory_order_release);

    acceptThread_ = std::thread(&EmbeddedHttpServer::AcceptLoop, this);
    ServerLogger::Info("Embedded HTTP server started on TCP 0.0.0.0:%u (modsDir='%s')",
                       static_cast<unsigned>(port), modsDir.string().c_str());
    return true;
}

void EmbeddedHttpServer::Stop() {
    std::lock_guard<std::mutex> lock(lifecycleMutex_);

    const bool wasRunning = running_.load(std::memory_order_acquire);
    const uint16_t oldPort = port_.load(std::memory_order_acquire);

    stopRequested_.store(true, std::memory_order_release);

    if (acceptThread_.joinable()) {
        acceptThread_.join();
    }

    SOCKET ls = static_cast<SOCKET>(listenSocket_);
    if (ls != INVALID_SOCKET) {
        closesocket(ls);
        listenSocket_ = static_cast<uintptr_t>(INVALID_SOCKET);
    }

    // Wait briefly for in-flight HTTP worker threads to finish cleanly.
    {
        std::unique_lock<std::mutex> wlock(workersMutex_);
        workersCv_.wait_for(wlock, std::chrono::seconds(5), [this]() {
            return activeWorkers_ == 0;
        });
    }

    running_.store(false, std::memory_order_release);
    port_.store(0, std::memory_order_release);

    if (wsaInitialized_) {
        WSACleanup();
        wsaInitialized_ = false;
    }

    if (wasRunning) {
        ServerLogger::Info("Embedded HTTP server stopped (was TCP port %u)", static_cast<unsigned>(oldPort));
    }
}

void EmbeddedHttpServer::AcceptLoop() {
    SOCKET ls = static_cast<SOCKET>(listenSocket_);
    while (!stopRequested_.load(std::memory_order_acquire)) {
        fd_set readSet{};
        FD_ZERO(&readSet);
        FD_SET(ls, &readSet);

        timeval tv{};
        tv.tv_sec  = 0;
        tv.tv_usec = 100000; // 100 ms poll timeout for responsive shutdown

        const int ready = select(0, &readSet, nullptr, nullptr, &tv);
        if (ready == SOCKET_ERROR) {
            if (!stopRequested_.load(std::memory_order_acquire)) {
                ServerLogger::Warn("HTTP select() error (WSA=%d)", WSAGetLastError());
            }
            break;
        }
        if (ready == 0 || !FD_ISSET(ls, &readSet)) {
            continue;
        }

        sockaddr_in clientAddr{};
        int addrLen = sizeof(clientAddr);
        SOCKET cs = accept(ls, reinterpret_cast<sockaddr*>(&clientAddr), &addrLen);
        if (cs == INVALID_SOCKET) {
            const int err = WSAGetLastError();
            if (err != WSAEWOULDBLOCK && !stopRequested_.load(std::memory_order_acquire)) {
                ServerLogger::FileWarn("HTTP accept() failed (WSA=%d)", err);
            }
            continue;
        }

        // Switch accepted socket back to blocking mode with explicit recv/send timeouts.
        u_long blocking = 0;
        ioctlsocket(cs, FIONBIO, &blocking);

        DWORD timeout = kSocketTimeoutMs;
        setsockopt(cs, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));
        setsockopt(cs, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));

        BOOL noDelay = TRUE;
        setsockopt(cs, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&noDelay), sizeof(noDelay));

        {
            std::lock_guard<std::mutex> wlock(workersMutex_);
            ++activeWorkers_;
        }

        const uintptr_t sockVal = static_cast<uintptr_t>(cs);
        std::thread([this, sockVal]() {
            HandleClientSocket(sockVal);
            {
                std::lock_guard<std::mutex> wlock(workersMutex_);
                --activeWorkers_;
            }
            workersCv_.notify_all();
        }).detach();
    }
}

void EmbeddedHttpServer::HandleClientSocket(uintptr_t sockHandle) {
    SOCKET cs = static_cast<SOCKET>(sockHandle);

    std::string request;
    request.reserve(1024);
    char recvBuf[1024]{};

    while (request.size() < kMaxRequestBytes) {
        if (stopRequested_.load(std::memory_order_acquire)) {
            closesocket(cs);
            return;
        }
        const int n = recv(cs, recvBuf, sizeof(recvBuf), 0);
        if (n <= 0) {
            closesocket(cs);
            return;
        }
        request.append(recvBuf, static_cast<size_t>(n));
        if (request.find("\r\n\r\n") != std::string::npos) {
            break;
        }
    }

    const size_t lineEnd = request.find("\r\n");
    if (lineEnd == std::string::npos) {
        SendSimpleResponse(cs, 400, "Bad Request", "Bad Request\n", true, stopRequested_);
        shutdown(cs, SD_SEND);
        closesocket(cs);
        return;
    }

    const std::string requestLine = request.substr(0, lineEnd);
    const size_t sp1 = requestLine.find(' ');
    const size_t sp2 = (sp1 != std::string::npos) ? requestLine.find(' ', sp1 + 1) : std::string::npos;
    if (sp1 == std::string::npos || sp2 == std::string::npos) {
        SendSimpleResponse(cs, 400, "Bad Request", "Bad Request\n", true, stopRequested_);
        shutdown(cs, SD_SEND);
        closesocket(cs);
        return;
    }

    const std::string method = requestLine.substr(0, sp1);
    const std::string target = requestLine.substr(sp1 + 1, sp2 - sp1 - 1);

    const bool isGet  = (method == "GET");
    const bool isHead = (method == "HEAD");
    if (!isGet && !isHead) {
        SendSimpleResponse(cs, 405, "Method Not Allowed", "Method Not Allowed\n", true, stopRequested_);
        shutdown(cs, SD_SEND);
        closesocket(cs);
        return;
    }

    // Strip query string / fragment and leading '/'
    std::string rawPath = target;
    if (const size_t qPos = rawPath.find_first_of("?#"); qPos != std::string::npos) {
        rawPath.resize(qPos);
    }
    if (rawPath.empty() || rawPath[0] != '/') {
        SendSimpleResponse(cs, 403, "Forbidden", "Forbidden\n", !isHead, stopRequested_);
        shutdown(cs, SD_SEND);
        closesocket(cs);
        return;
    }
    rawPath.erase(0, 1);

    // Reject path traversal / nested slashes before AND after URL-decoding.
    if (rawPath.find("..") != std::string::npos ||
        rawPath.find('/') != std::string::npos ||
        rawPath.find('\\') != std::string::npos) {
        ServerLogger::FileWarn("HTTP 403 rejected raw target '%s'", target.c_str());
        SendSimpleResponse(cs, 403, "Forbidden", "Forbidden\n", !isHead, stopRequested_);
        shutdown(cs, SD_SEND);
        closesocket(cs);
        return;
    }

    std::string fileName;
    if (!UrlDecode(rawPath, fileName) || !Crc32Cache::IsSafeModelFilename(fileName)) {
        ServerLogger::FileWarn("HTTP 403 rejected decoded target '%s'", target.c_str());
        SendSimpleResponse(cs, 403, "Forbidden", "Forbidden\n", !isHead, stopRequested_);
        shutdown(cs, SD_SEND);
        closesocket(cs);
        return;
    }

    CachedAssetInfo asset{};
    if (!cache_.ResolveAsset(fileName, asset)) {
        ServerLogger::FileInfo("HTTP 404 '%s'", fileName.c_str());
        SendSimpleResponse(cs, 404, "Not Found", "Not Found\n", !isHead, stopRequested_);
        shutdown(cs, SD_SEND);
        closesocket(cs);
        return;
    }

    std::ifstream file(asset.fullPath, std::ios::binary);
    if (!file.is_open()) {
        ServerLogger::FileWarn("HTTP 404 failed to open '%s'", asset.fullPath.string().c_str());
        SendSimpleResponse(cs, 404, "Not Found", "Not Found\n", !isHead, stopRequested_);
        shutdown(cs, SD_SEND);
        closesocket(cs);
        return;
    }

    file.seekg(0, std::ios::end);
    const std::streamoff actualSize = file.tellg();
    if (actualSize < 0) {
        SendSimpleResponse(cs, 500, "Internal Server Error", "Read error\n", !isHead, stopRequested_);
        shutdown(cs, SD_SEND);
        closesocket(cs);
        return;
    }
    file.seekg(0, std::ios::beg);

    char header[512]{};
    const int hdrLen = std::snprintf(
        header, sizeof(header),
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: application/octet-stream\r\n"
        "Content-Length: %lld\r\n"
        "Connection: close\r\n"
        "\r\n",
        static_cast<long long>(actualSize)
    );

    if (hdrLen > 0 && SendAll(cs, header, static_cast<size_t>(hdrLen), stopRequested_)) {
        if (isGet && actualSize > 0) {
            std::vector<char> chunk(kStreamChunkSize);
            while (file.good() && !stopRequested_.load(std::memory_order_acquire)) {
                file.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
                const std::streamsize got = file.gcount();
                if (got <= 0) {
                    break;
                }
                if (!SendAll(cs, chunk.data(), static_cast<size_t>(got), stopRequested_)) {
                    break;
                }
            }
        }
        ServerLogger::FileInfo("HTTP 200 %s '/%s' (%lld bytes)",
                               method.c_str(), fileName.c_str(), static_cast<long long>(actualSize));
    }

    shutdown(cs, SD_SEND);
    closesocket(cs);
}

} // namespace customveh_srv
