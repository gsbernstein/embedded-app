#if CONFIG_USE_BLE_SERVER_SETTINGS

#include "BLEManagement.hpp"

#include <algorithm>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include "Communications/BLEManager.hpp"
#include "Misc/Dispatch.hpp"
#include "Misc/PowerManager.hpp"
#include "sindarin-debug.h"

namespace {

constexpr int NOTIFY_MAX_ATTEMPTS = 5;
constexpr int NOTIFY_RETRY_DELAY_MS = 15;
constexpr int CHUNK_PACING_DELAY_MS = 15;
constexpr size_t MIN_NOTIFY_PAYLOAD = 20;
constexpr size_t MAX_NOTIFY_PAYLOAD = 480;

} // namespace

void BLEManagement::configureCharacteristics(BLEService *service) {
    BLECharacteristic *characteristic = service->createCharacteristic(
        BLEUUID(CHARACTERISTIC_UUID), NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::NOTIFY);
    characteristic->setCallbacks(new CharacteristicCallbacks(this));
    characteristic_ = characteristic;

    BLEManager::getInstance()->addPersistentDisconnectionCallback(
        [this]() { protocol_.onDisconnect(); });
}

void BLEManagement::CharacteristicCallbacks::onSubscribe(NimBLECharacteristic *characteristic,
                                                         NimBLEConnInfo &connInfo,
                                                         uint16_t subValue) {
    if (subValue == 0) {
        enclosed_->protocol_.onDisconnect();
    }
}

void BLEManagement::CharacteristicCallbacks::onWrite(NimBLECharacteristic *characteristic,
                                                     NimBLEConnInfo &connInfo) {
    std::string command = characteristic->getValue();
    if (command.empty()) {
        return;
    }

    PowerManager::getInstance().feedInactivityTimer();

    const uint16_t connHandle = connInfo.getConnHandle();
    const uint16_t mtu = connInfo.getMTU();
    const size_t maxPayload =
        std::clamp<size_t>(mtu > 3 ? static_cast<size_t>(mtu - 3) : MIN_NOTIFY_PAYLOAD,
                           MIN_NOTIFY_PAYLOAD, MAX_NOTIFY_PAYLOAD);

    BLEManagement *mgmt = enclosed_;
    DispatchGetCore0BackgroundQueue()->dispatch(
        [mgmt, characteristic, connHandle, command, maxPayload]() {
        auto sendPacket = [mgmt, characteristic, connHandle](const uint8_t *data,
                                                             size_t len) -> bool {
            for (int attempt = 0; attempt < NOTIFY_MAX_ATTEMPTS; attempt++) {
                if (mgmt->protocol_.isTransferCancelled()) {
                    return false;
                }
                if (characteristic->notify(data, len, connHandle)) {
                    return true;
                }
                vTaskDelay(pdMS_TO_TICKS(NOTIFY_RETRY_DELAY_MS));
            }
            log_w("BLEManagement notify failed after retries (len=%zu)", len);
            return false;
        };
        auto delayBetweenChunks = []() { vTaskDelay(pdMS_TO_TICKS(CHUNK_PACING_DELAY_MS)); };
        mgmt->protocol_.handleCommand(connHandle, command, maxPayload, sendPacket,
                                      delayBetweenChunks);
    });
}

#endif
