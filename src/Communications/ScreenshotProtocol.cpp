#include "ScreenshotProtocol.hpp"

#include <ArduinoJson.h>
#include <StringUtil/StringUtil.hpp>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <vector>

#include "Misc/Crypto.hpp"
#include "Models/Json.hpp"

namespace {

constexpr size_t MIN_PAYLOAD_BYTES = 20;
constexpr size_t MAX_PAYLOAD_BYTES = 480;
constexpr size_t LIST_DELAY_STRIDE = 4;

auto trimWhitespace(const std::string &input) -> std::string {
    size_t start = 0;
    while (start < input.size() && std::isspace(static_cast<unsigned char>(input[start])) != 0) {
        start++;
    }
    size_t end = input.size();
    while (end > start && std::isspace(static_cast<unsigned char>(input[end - 1])) != 0) {
        end--;
    }
    return input.substr(start, end - start);
}

} // namespace

void ScreenshotProtocol::onDisconnect() {
    transferCancelled_.store(true);
    std::lock_guard<std::mutex> lock(stateMutex_);
    sessionGeneration_++;
    authed_ = false;
    connHandle_ = 0xFFFF;
}

auto ScreenshotProtocol::isAuthenticated() const -> bool {
    std::lock_guard<std::mutex> lock(stateMutex_);
    return authed_;
}

void ScreenshotProtocol::handleCommand(uint16_t connHandle, const std::string &command,
                                       size_t maxPayloadBytes, const SendPacketFn &sendPacket,
                                       const DelayFn &delayBetweenChunks) {
    if (!sendPacket) {
        return;
    }

    auto sendText = [&sendPacket](const std::string &msg) -> bool {
        std::vector<uint8_t> packet;
        packet.reserve(1 + msg.size());
        packet.push_back(FRAME_TEXT);
        packet.insert(packet.end(), msg.begin(), msg.end());
        return sendPacket(packet.data(), packet.size());
    };

    uint64_t generation = 0;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        transferCancelled_.store(false);
        if (connHandle != connHandle_) {
            authed_ = false;
            connHandle_ = connHandle;
        }
        generation = sessionGeneration_;
    }

    const std::string trimmed = trimWhitespace(command);
    if (trimmed.empty()) {
        return;
    }

    std::string verb;
    std::string arg;
    const auto spacePos = trimmed.find(' ');
    if (spacePos != std::string::npos) {
        verb = trimmed.substr(0, spacePos);
        arg = trimWhitespace(trimmed.substr(spacePos + 1));
    } else {
        verb = trimmed;
    }
    std::transform(verb.begin(), verb.end(), verb.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });

    if (verb == "NONCE") {
        sendText("NONCE " + auth_.createChallenge());
        return;
    }

    if (verb == "AUTH") {
        const bool valid = auth_.verifyChallenge(AUTH_SCOPE, arg);
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            if (sessionGeneration_ != generation || connHandle_ != connHandle) {
                return;
            }
            authed_ = valid;
        }
        sendText(valid ? "AUTH OK" : "AUTH ERR");
        return;
    }

    if (!isAuthenticated()) {
        sendText("ERR UNAUTH");
        return;
    }

    if (verb == "INFO") {
        const DeviceInfo info = infoProvider_ ? infoProvider_() : DeviceInfo{};
        auto doc = std::make_unique<SpiRamJsonDocument>(512);
        (*doc)["serial"] = info.serial;
        (*doc)["version"] = info.version;
        (*doc)["git"] = info.git;
        (*doc)["free_space"] = info.freeSpace;
        (*doc)["screenshots"] = store_.count();
        std::string json;
        serializeJson(*doc, json);
        sendText("INFO " + json);
        return;
    }

    if (verb == "LIST") {
        auto entries = store_.list();
        if (!sendText("LIST_START " + std::to_string(entries.size()))) {
            return;
        }
        for (size_t i = 0; i < entries.size(); i++) {
            if (!sendText(
                    StringFormat("LIST_ITEM %s %zu", entries[i].name.c_str(), entries[i].size))) {
                return;
            }
            if (delayBetweenChunks && ((i + 1) % LIST_DELAY_STRIDE == 0)) {
                delayBetweenChunks();
            }
        }
        sendText("LIST_END");
        return;
    }

    if (verb == "GET") {
        if (!ScreenshotStore::isValidFilename(arg)) {
            sendText("ERR INVALID_NAME");
            return;
        }
        SpiramVector<uint8_t> data;
        if (!store_.read(arg, data)) {
            sendText("ERR NOT_FOUND");
            return;
        }

        const std::string sha = CalculateBufferHash(data.data(), data.size());
        transferCancelled_.store(false);

        if (!sendText(
                StringFormat("DATA_START %s %zu %s", arg.c_str(), data.size(), sha.c_str()))) {
            return;
        }
        if (delayBetweenChunks) {
            delayBetweenChunks();
        }

        const size_t effectivePayload =
            std::clamp(maxPayloadBytes, MIN_PAYLOAD_BYTES, MAX_PAYLOAD_BYTES);
        const size_t chunkSize = effectivePayload - BINARY_HEADER_SIZE;
        std::vector<uint8_t> packet(BINARY_HEADER_SIZE + chunkSize);

        for (size_t offset = 0; offset < data.size(); offset += chunkSize) {
            if (transferCancelled_.load()) {
                return;
            }
            const size_t chunkLen = std::min(chunkSize, data.size() - offset);
            packet[0] = FRAME_BINARY;
            packet[1] = static_cast<uint8_t>(offset & 0xFFU);
            packet[2] = static_cast<uint8_t>((offset >> 8) & 0xFFU);
            packet[3] = static_cast<uint8_t>((offset >> 16) & 0xFFU);
            packet[4] = static_cast<uint8_t>((offset >> 24) & 0xFFU);
            std::memcpy(packet.data() + BINARY_HEADER_SIZE, data.data() + offset, chunkLen);

            if (!sendPacket(packet.data(), BINARY_HEADER_SIZE + chunkLen)) {
                return;
            }
            if (delayBetweenChunks) {
                delayBetweenChunks();
            }
        }

        if (transferCancelled_.load()) {
            return;
        }
        sendText(StringFormat("DATA_END %s %zu %s", arg.c_str(), data.size(), sha.c_str()));
        return;
    }

    if (verb == "DEL") {
        if (!ScreenshotStore::isValidFilename(arg)) {
            sendText("ERR INVALID_NAME");
            return;
        }
        if (store_.remove(arg)) {
            sendText("DEL OK " + arg);
        } else {
            sendText("ERR NOT_FOUND");
        }
        return;
    }

    if (verb == "DEL_ALL") {
        const size_t deleted = store_.removeAll();
        sendText(StringFormat("DEL_ALL OK %zu", deleted));
        return;
    }

    if (verb == "CAPTURE") {
        if (!captureFn_) {
            sendText("ERR CAPTURE_UNSUPPORTED");
            return;
        }
        std::string savedName;
        size_t savedSize = 0;
        if (captureFn_(&savedName, &savedSize)) {
            sendText(StringFormat("CAPTURE OK %s %zu", savedName.c_str(), savedSize));
        } else {
            sendText("ERR CAPTURE_FAILED");
        }
        return;
    }

    sendText("ERR UNKNOWN");
}
