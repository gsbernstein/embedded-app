#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <utility>

#include "Communications/DeviceAuth.hpp"
#include "Storage/ScreenshotStore.hpp"

// Pure C++ protocol handler for authenticated remote screenshot management over BLE (or any
// packetized transport). Kept independent of NimBLE headers so it can be unit-tested directly.
class ScreenshotProtocol {
public:
    static constexpr uint8_t FRAME_TEXT = 0x01;
    static constexpr uint8_t FRAME_BINARY = 0x02;
    static constexpr size_t BINARY_HEADER_SIZE = 5;
    static constexpr const char *AUTH_SCOPE = "sol-manage";

    struct DeviceInfo {
        std::string serial;
        std::string version;
        std::string git;
        std::string freeSpace;
    };

    using DeviceInfoProvider = std::function<DeviceInfo()>;
    using SendPacketFn = std::function<bool(const uint8_t *data, size_t len)>;
    using DelayFn = std::function<void()>;

    ScreenshotProtocol(DeviceAuth &auth, ScreenshotStore &store, DeviceInfoProvider infoProvider,
                       ScreenshotStore::CaptureCallback captureFn = nullptr)
        : auth_(auth), store_(store), infoProvider_(std::move(infoProvider)),
          captureFn_(std::move(captureFn)) {}
    ScreenshotProtocol(const ScreenshotProtocol &) = delete;
    auto operator=(const ScreenshotProtocol &) -> ScreenshotProtocol & = delete;

    void onDisconnect();
    [[nodiscard]] auto isAuthenticated() const -> bool;
    [[nodiscard]] auto isTransferCancelled() const -> bool { return transferCancelled_.load(); }

    void handleCommand(uint16_t connHandle, const std::string &command, size_t maxPayloadBytes,
                       const SendPacketFn &sendPacket, const DelayFn &delayBetweenChunks = nullptr);

private:
    DeviceAuth &auth_;
    ScreenshotStore &store_;
    DeviceInfoProvider infoProvider_;
    ScreenshotStore::CaptureCallback captureFn_;

    mutable std::mutex stateMutex_;
    bool authed_ = false;
    uint16_t connHandle_ = 0xFFFF;
    uint64_t sessionGeneration_ = 0;
    std::atomic<bool> transferCancelled_{false};
};
