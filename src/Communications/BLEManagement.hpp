#pragma once

#if CONFIG_USE_BLE_SERVER_SETTINGS

#include <NimBLEDevice.h>

#include "Communications/BLEAbstractions.hpp"
#include "Communications/ScreenshotProtocol.hpp"

// Exposes the management GATT characteristic inside BLESindarinService for authenticated
// wireless access to screenshots and device metadata from Web Bluetooth.
class BLEManagement : public BLECharacteristicProvider {
public:
    static constexpr const char *CHARACTERISTIC_UUID = "611f68af-5ffe-4944-9b8f-ef6773326269";

    explicit BLEManagement(ScreenshotProtocol &protocol) : protocol_(protocol) {}
    BLEManagement(const BLEManagement &) = delete;
    auto operator=(const BLEManagement &) -> BLEManagement & = delete;
    ~BLEManagement() override = default;

    void configureCharacteristics(BLEService *service) override;

private:
    class CharacteristicCallbacks : public BLECharacteristicCallbacks {
    public:
        explicit CharacteristicCallbacks(BLEManagement *enclosure) : enclosed_(enclosure) {}

        void onWrite(NimBLECharacteristic *characteristic, NimBLEConnInfo &connInfo) override;
        void onSubscribe(NimBLECharacteristic *characteristic, NimBLEConnInfo &connInfo,
                         uint16_t subValue) override;

    private:
        BLEManagement *enclosed_;
    };

    ScreenshotProtocol &protocol_;
    BLECharacteristic *characteristic_ = nullptr;
};

#endif
