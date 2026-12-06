#include "DeviceAuth.hpp"

#include <StringUtil/StringUtil.hpp>
#include <algorithm>
#include <cctype>
#include <esp_timer.h>
#include <mbedtls/md.h>
#include <sstream>
#if SIMULATOR
#include <random>
#else
#include <esp_random.h>
#endif

#include "Misc/DirectCommand.hpp"
#include "Storage/PreferencesStore.hpp"
#include "sindarin-debug.h"

namespace {

constexpr size_t NONCE_BYTES = 16;

auto toHexLower(const uint8_t *bytes, size_t len) -> std::string {
    static constexpr char digits[] = "0123456789abcdef";
    std::string hex(len * 2, '0');
    for (size_t i = 0; i < len; i++) {
        hex[i * 2] = digits[(bytes[i] >> 4) & 0x0F];
        hex[i * 2 + 1] = digits[bytes[i] & 0x0F];
    }
    return hex;
}

auto isValidLabel(const std::string &label) -> bool {
    return !label.empty() && label.size() <= DeviceAuth::MAX_LABEL_LENGTH &&
           std::all_of(label.begin(), label.end(), [](unsigned char c) {
               return std::isalnum(c) != 0 || c == '-' || c == '_' || c == '.' || c == '@';
           });
}

auto isValidKey(const std::string &key) -> bool {
    return key.size() >= DeviceAuth::MIN_KEY_HEX_LENGTH &&
           key.size() <= DeviceAuth::MAX_KEY_HEX_LENGTH && key.size() % 2 == 0 &&
           std::all_of(key.begin(), key.end(),
                       [](unsigned char c) { return std::isxdigit(c) != 0; });
}

auto currentTimeUs(int64_t nowUs) -> int64_t { return nowUs >= 0 ? nowUs : esp_timer_get_time(); }

void fillRandomBytes(uint8_t *buf, size_t len) {
#if SIMULATOR
    std::random_device rd;
    for (size_t i = 0; i < len; i++) {
        buf[i] = static_cast<uint8_t>(rd() & 0xFF);
    }
#else
    esp_fill_random(buf, len);
#endif
}

} // namespace

auto DeviceAuth::hmacSha256Hex(const std::string &key, const std::string &message) -> std::string {
    mbedtls_md_context_t ctx{};
    mbedtls_md_init(&ctx);
    const mbedtls_md_info_t *info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if (info == nullptr) {
        mbedtls_md_free(&ctx);
        return "";
    }

    uint8_t digest[32] = {};
    bool ok = mbedtls_md_setup(&ctx, info, 1) == 0 &&
              mbedtls_md_hmac_starts(&ctx, reinterpret_cast<const uint8_t *>(key.data()),
                                     key.size()) == 0 &&
              mbedtls_md_hmac_update(&ctx, reinterpret_cast<const uint8_t *>(message.data()),
                                     message.size()) == 0 &&
              mbedtls_md_hmac_finish(&ctx, digest) == 0;
    mbedtls_md_free(&ctx);
    if (!ok) {
        return "";
    }
    return toHexLower(digest, sizeof(digest));
}

auto DeviceAuth::sha256Hex(const uint8_t *data, size_t len) -> std::string {
    if (data == nullptr && len > 0) {
        return "";
    }
    mbedtls_md_context_t ctx{};
    mbedtls_md_init(&ctx);
    const mbedtls_md_info_t *info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    if (info == nullptr) {
        mbedtls_md_free(&ctx);
        return "";
    }

    uint8_t digest[32] = {};
    bool ok = mbedtls_md_setup(&ctx, info, 0) == 0 && mbedtls_md_starts(&ctx) == 0 &&
              (len == 0 || mbedtls_md_update(&ctx, data, len) == 0) &&
              mbedtls_md_finish(&ctx, digest) == 0;
    mbedtls_md_free(&ctx);
    if (!ok) {
        return "";
    }
    return toHexLower(digest, sizeof(digest));
}

auto DeviceAuth::constantTimeHexEquals(const std::string &expected, const std::string &actual)
    -> bool {
    if (expected.empty() || expected.size() != actual.size()) {
        return false;
    }
    uint8_t diff = 0;
    for (size_t i = 0; i < expected.size(); i++) {
        auto lowerActual = static_cast<char>(std::tolower(static_cast<unsigned char>(actual[i])));
        diff |= static_cast<uint8_t>(expected[i] ^ lowerActual);
    }
    return diff == 0;
}

auto DeviceAuth::createChallenge(int64_t nowUs) -> std::string {
    uint8_t bytes[NONCE_BYTES] = {};
    fillRandomBytes(bytes, sizeof(bytes));
    std::string nonce = toHexLower(bytes, sizeof(bytes));

    std::lock_guard<std::mutex> lock(challengeMutex_);
    nonce_ = nonce;
    nonceCreatedUs_ = currentTimeUs(nowUs);
    return nonce;
}

auto DeviceAuth::verifyChallenge(const std::string &scope, const std::string &signature,
                                 int64_t nowUs) -> bool {
    std::string nonce;
    int64_t createdUs = 0;
    {
        std::lock_guard<std::mutex> lock(challengeMutex_);
        nonce = std::move(nonce_);
        createdUs = nonceCreatedUs_;
        nonce_.clear();
        nonceCreatedUs_ = 0;
    }
    const int64_t currentUs = currentTimeUs(nowUs);
    if (nonce.empty() || currentUs < createdUs || currentUs - createdUs > CHALLENGE_LIFETIME_US) {
        return false;
    }

    const std::string payload = scope + ":" + nonce;
    bool valid = false;
    for (const auto &key : pairedKeys()) {
        valid |= constantTimeHexEquals(hmacSha256Hex(key, payload), signature);
    }
    return valid;
}

auto DeviceAuth::loadKeysLocked() const -> std::vector<PairedKey> {
    std::vector<PairedKey> keys;
    std::istringstream lines(prefs_.pairedKeys.get().value_or(""));
    std::string line;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        auto colon = line.find(':');
        if (colon != std::string::npos) {
            keys.push_back({line.substr(0, colon), line.substr(colon + 1)});
        }
    }
    return keys;
}

void DeviceAuth::saveKeysLocked(const std::vector<PairedKey> &keys) const {
    if (keys.empty()) {
        prefs_.pairedKeys.remove();
        return;
    }
    std::string value;
    for (const auto &entry : keys) {
        value += entry.label + ":" + entry.key + "\n";
    }
    prefs_.pairedKeys.set(value);
}

auto DeviceAuth::pairedKeys() const -> std::vector<std::string> {
    std::lock_guard<std::mutex> lock(keysMutex_);
    std::vector<std::string> result;
    for (auto &entry : loadKeysLocked()) {
        result.push_back(std::move(entry.key));
    }
    return result;
}

auto DeviceAuth::pair(const std::string &label, const std::string &hexKey, std::string *error)
    -> bool {
    if (!isValidLabel(label)) {
        if (error != nullptr) {
            *error = "invalid label";
        }
        return false;
    }
    if (!isValidKey(hexKey)) {
        if (error != nullptr) {
            *error = "key must be 32-128 hex chars";
        }
        return false;
    }

    std::string key = hexKey;
    std::transform(key.begin(), key.end(), key.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });

    std::lock_guard<std::mutex> lock(keysMutex_);
    auto keys = loadKeysLocked();
    auto existing = std::find_if(keys.begin(), keys.end(),
                                 [&label](const PairedKey &entry) { return entry.label == label; });
    if (existing != keys.end()) {
        existing->key = key;
    } else if (keys.size() >= MAX_PAIRED_KEYS) {
        if (error != nullptr) {
            *error = "too many paired keys (UNPAIR one)";
        }
        return false;
    } else {
        keys.push_back({label, key});
    }
    saveKeysLocked(keys);
    log_i("Paired auth key '%s'", label.c_str());
    return true;
}

auto DeviceAuth::unpair(const std::string &label) -> size_t {
    std::lock_guard<std::mutex> lock(keysMutex_);
    auto keys = loadKeysLocked();
    auto before = keys.size();
    if (label.empty()) {
        keys.clear();
    } else {
        keys.erase(
            std::remove_if(keys.begin(), keys.end(),
                           [&label](const PairedKey &entry) { return entry.label == label; }),
            keys.end());
    }
    saveKeysLocked(keys);
    log_i("Unpaired %zu key(s)", before - keys.size());
    return before - keys.size();
}

auto DeviceAuth::pairedLabels() const -> std::vector<std::string> {
    std::lock_guard<std::mutex> lock(keysMutex_);
    std::vector<std::string> labels;
    for (auto &entry : loadKeysLocked()) {
        labels.push_back(std::move(entry.label));
    }
    return labels;
}

auto DeviceAuth::hasPairedKeys() const -> bool {
    std::lock_guard<std::mutex> lock(keysMutex_);
    return !loadKeysLocked().empty();
}

void DeviceAuth::registerCommands(DirectCommand &directCommand) {
    directCommand.addCommandHandler([this](const std::string &command, const std::string &payload,
                                           const DirectCommand::TxLine &txLine) {
        if (command == "PAIR") {
            auto space = payload.find(' ');
            std::string error = "usage: PAIR <label> <hexkey>";
            if (space != std::string::npos &&
                pair(payload.substr(0, space), payload.substr(space + 1), &error)) {
                txLine("PAIR OK " + payload.substr(0, space));
            } else {
                txLine("PAIR ERROR " + error);
            }
            return true;
        }
        if (command == "UNPAIR") {
            txLine(StringFormat("UNPAIR OK %zu", unpair(payload)));
            return true;
        }
        if (command == "PAIRED") {
            std::string labels;
            for (const auto &label : pairedLabels()) {
                labels += (labels.empty() ? "" : ",") + label;
            }
            txLine("PAIRED " + labels);
            return true;
        }
        return false;
    });
}
