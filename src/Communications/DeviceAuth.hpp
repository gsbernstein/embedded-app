#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

class DirectCommand;
class PreferencesStore;

// Manages paired browser/computer HMAC keys stored in NVS ("wflash-keys") and single-use
// challenge-response verification for wireless management (BLE screenshot transfer, OTA, etc.).
class DeviceAuth {
public:
    static constexpr size_t MAX_PAIRED_KEYS = 4;
    static constexpr size_t MAX_LABEL_LENGTH = 32;
    static constexpr size_t MIN_KEY_HEX_LENGTH = 32;
    static constexpr size_t MAX_KEY_HEX_LENGTH = 128;
    static constexpr int64_t CHALLENGE_LIFETIME_US = 30LL * 1000 * 1000;

    using KeysRevokedCallback = std::function<void()>;

    explicit DeviceAuth(PreferencesStore &prefs) : prefs_(prefs) {}
    DeviceAuth(const DeviceAuth &) = delete;
    auto operator=(const DeviceAuth &) -> DeviceAuth & = delete;

    // Invoked after unpair() removes one or more keys so active sessions can be invalidated.
    void setKeysRevokedCallback(KeysRevokedCallback cb) { keysRevokedCallback_ = std::move(cb); }

    // Hex HMAC-SHA256 of `message` using `key`, or "" on failure.
    static auto hmacSha256Hex(const std::string &key, const std::string &message) -> std::string;
    // Constant-time case-insensitive comparison of lowercase hex `expected` against `actual`.
    static auto constantTimeHexEquals(const std::string &expected, const std::string &actual)
        -> bool;

    // Adds or replaces the key for `label`. Returns false and sets `error` (if non-null) on
    // invalid input or when MAX_PAIRED_KEYS is reached.
    auto pair(const std::string &label, const std::string &hexKey, std::string *error = nullptr)
        -> bool;
    // Removes the key for `label`, or all keys if `label` is empty. Returns count removed.
    auto unpair(const std::string &label) -> size_t;
    [[nodiscard]] auto pairedLabels() const -> std::vector<std::string>;
    [[nodiscard]] auto hasPairedKeys() const -> bool;

    // Generates a single-use hex nonce valid for CHALLENGE_LIFETIME_US.
    auto createChallenge(int64_t nowUs = -1) -> std::string;
    // Verifies HMAC(key, scope + ":" + nonce) against any paired key and consumes the nonce.
    auto verifyChallenge(const std::string &scope, const std::string &signature, int64_t nowUs = -1)
        -> bool;

    // Registers PAIR / UNPAIR / PAIRED commands on the USB serial control port.
    void registerCommands(DirectCommand &directCommand);

private:
    struct PairedKey {
        std::string label;
        std::string key;
    };

    PreferencesStore &prefs_;
    mutable std::mutex keysMutex_;
    std::mutex challengeMutex_;
    std::string nonce_;
    int64_t nonceCreatedUs_ = 0;
    KeysRevokedCallback keysRevokedCallback_;

    [[nodiscard]] auto loadKeysLocked() const -> std::vector<PairedKey>;
    void saveKeysLocked(const std::vector<PairedKey> &keys) const;
    [[nodiscard]] auto pairedKeys() const -> std::vector<std::string>;
};
