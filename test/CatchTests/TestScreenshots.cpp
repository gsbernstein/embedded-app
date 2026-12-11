#include <ArduinoJson.h>
#include <Defer/Defer.hpp>
#include <catch_amalgamated.hpp>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <stb_image.h>
#include <string>
#include <unistd.h>
#include <vector>

#include "Communications/DeviceAuth.hpp"
#include "Communications/ScreenshotProtocol.hpp"
#include "DisplayUtil.hpp"
#include "Inputs/RemoteInput.hpp"
#include "Inputs/SimultaneousPressDetector.hpp"
#include "Inputs/TurnTouch.hpp"
#include "Misc/Crypto.hpp"
#include "Storage/PosixFileSystem.hpp"
#include "Storage/PreferencesStore.hpp"
#include "Storage/ScreenshotStore.hpp"

namespace {

auto MakeTempDir() -> std::string {
    std::string tmpl = "/tmp/sol-screenshots-test-XXXXXX";
    char *created = mkdtemp(tmpl.data());
    REQUIRE(created != nullptr);
    return std::string(created);
}

auto FormatLocalTimestampName(time_t timestamp) -> std::string {
    struct tm tmBuf {};
    localtime_r(&timestamp, &tmBuf);
    char buf[32] = {};
    REQUIRE(std::strftime(buf, sizeof(buf), "%Y%m%d-%H%M%S", &tmBuf) != 0);
    return std::string(buf);
}

struct CapturedFrames {
    std::vector<std::string> texts;
    std::vector<std::vector<uint8_t>> binaries;
};

auto CollectProtocolResponse(ScreenshotProtocol &protocol, uint16_t connHandle,
                             const std::string &command, size_t maxPayloadBytes = 64)
    -> CapturedFrames {
    CapturedFrames out;
    protocol.handleCommand(
        connHandle, command, maxPayloadBytes, [&out](const uint8_t *data, size_t len) -> bool {
            if (len == 0) {
                return false;
            }
            if (data[0] == ScreenshotProtocol::FRAME_TEXT) {
                out.texts.emplace_back(reinterpret_cast<const char *>(data + 1), len - 1);
            } else if (data[0] == ScreenshotProtocol::FRAME_BINARY) {
                out.binaries.emplace_back(data, data + len);
            }
            return true;
        });
    return out;
}

} // namespace

TEST_CASE("Screenshot remote input button mappings", "[screenshots]") {
    REQUIRE(DecodeTurntouch(TT_MULTI_E_W) == RemoteCommand::SCREENSHOT);
    REQUIRE(DecodeTurntouch(TT_N_DOUBLE) == RemoteCommand::ENTER);

    REQUIRE(DecodePageTurner(PT_MULTI_E_W) == RemoteCommand::SCREENSHOT);
    REQUIRE(DecodePageTurner(PT_C_PRESS) == RemoteCommand::ENTER);
    REQUIRE(DecodePageTurner(PT_C_HOLD) == RemoteCommand::ENTER);

    REQUIRE(std::string(CodeToString(RemoteCommand::SCREENSHOT)) == "Screenshot");
}

TEST_CASE("Simultaneous Left+Right press synthesis", "[screenshots]") {
    SimultaneousPressDetector detector;

    // Non-Left/Right commands pass through untouched, including combined
    // multi-button codes from remotes that send them.
    REQUIRE(detector.feed(RemoteCommand::SCREENSHOT, 1000) == RemoteCommand::SCREENSHOT);
    REQUIRE(detector.feed(RemoteCommand::UP, 1000) == RemoteCommand::UP);

    // A lone Left is held (not delivered right away) and flushed exactly once
    // when its chord window expires.
    REQUIRE(detector.feed(RemoteCommand::LEFT, 2000) == RemoteCommand::NONE);
    REQUIRE(detector.flush(2000 + SimultaneousPressDetector::PRESS_WINDOW_MS - 1) ==
            RemoteCommand::NONE);
    REQUIRE(detector.flush(2000 + SimultaneousPressDetector::PRESS_WINDOW_MS) ==
            RemoteCommand::LEFT);
    REQUIRE(detector.flush(99999) == RemoteCommand::NONE);

    // Near-simultaneous Left+Right consumes both presses and emits SCREENSHOT
    // exactly once — no stray navigation event sneaks through.
    REQUIRE(detector.feed(RemoteCommand::RIGHT, 5000) == RemoteCommand::NONE);
    REQUIRE(detector.feed(RemoteCommand::LEFT, 5001) == RemoteCommand::SCREENSHOT);
    // The chord cleared the hold; a later flush finds nothing.
    REQUIRE(detector.flush(999999) == RemoteCommand::NONE);

    // Presses beyond the window don't pair: the stale hold is delivered and
    // the new press starts a fresh window.
    REQUIRE(detector.feed(RemoteCommand::LEFT, 10000) == RemoteCommand::NONE);
    REQUIRE(detector.feed(RemoteCommand::RIGHT, 10000 + SimultaneousPressDetector::PRESS_WINDOW_MS +
                                                    1) == RemoteCommand::LEFT);
    REQUIRE(detector.flush(10000 + 2 * SimultaneousPressDetector::PRESS_WINDOW_MS + 1) ==
            RemoteCommand::RIGHT);

    // Rapid same-button repeats don't starve: each held press is delivered in
    // order.
    REQUIRE(detector.feed(RemoteCommand::LEFT, 20000) == RemoteCommand::NONE);
    REQUIRE(detector.feed(RemoteCommand::LEFT, 20100) == RemoteCommand::LEFT);
    REQUIRE(detector.feed(RemoteCommand::LEFT, 20200) == RemoteCommand::LEFT);
    REQUIRE(detector.flush(20200 + SimultaneousPressDetector::PRESS_WINDOW_MS) ==
            RemoteCommand::LEFT);

    // Exactly at the window boundary still chords.
    REQUIRE(detector.feed(RemoteCommand::RIGHT, 30000) == RemoteCommand::NONE);
    REQUIRE(
        detector.feed(RemoteCommand::LEFT, 30000 + SimultaneousPressDetector::PRESS_WINDOW_MS) ==
        RemoteCommand::SCREENSHOT);

    // A non-chord command arriving while a press is held flushes the held press
    // before forwarding the new command so press ordering is preserved.
    std::vector<RemoteCommand> delivered;
    detector.setHeldPressCallback([&delivered](RemoteCommand cmd) { delivered.push_back(cmd); });
    REQUIRE(detector.feed(RemoteCommand::LEFT, 40000) == RemoteCommand::NONE);
    REQUIRE(detector.feed(RemoteCommand::ENTER, 40050) == RemoteCommand::ENTER);
    REQUIRE(delivered == std::vector<RemoteCommand>{RemoteCommand::LEFT});
    REQUIRE(detector.flush(999999) == RemoteCommand::NONE);
}

TEST_CASE("Display copyCurrentScreenGrayscale and ScreenshotStore PNG storage", "[screenshots]") {
    const std::string tempDir = MakeTempDir();
    defer { std::filesystem::remove_all(tempDir); };

    PosixFileSystem fs(tempDir);
    REQUIRE(fs.begin());
    ScreenshotStore store(fs);

    auto display = createDisplay();
    display->fillScreen(display->bg);
    display->fillRect(16, 32, 64, 48, display->fg);
    display->updateDisplay(DisplaySystem::UpdateType::FULL, false);

    SpiramVector<uint8_t> pixels;
    uint16_t width = 0;
    uint16_t height = 0;
    REQUIRE(display->copyCurrentScreenGrayscale(pixels, width, height));
    REQUIRE(width == 256);
    REQUIRE(height == 256);
    REQUIRE(pixels.size() == 256U * 256U);
    REQUIRE(pixels[0] != pixels[32U * 256U + 16U]);

    const time_t fixedTs = 1735689600;
    const std::string expectedBase = FormatLocalTimestampName(fixedTs);

    std::string savedName1;
    size_t savedSize1 = 0;
    REQUIRE(store.capture(*display, &savedName1, fixedTs, &savedSize1));
    REQUIRE(savedName1 == "shot-0001-" + expectedBase + ".png");
    REQUIRE(savedSize1 > 0);

    std::string savedName2;
    REQUIRE(store.capture(*display, &savedName2, fixedTs));
    REQUIRE(savedName2 == "shot-0002-" + expectedBase + ".png");

    std::string fallbackName1;
    std::string fallbackName2;
    REQUIRE(store.capture(*display, &fallbackName1, 0));
    REQUIRE(fallbackName1 == "shot-0003.png");
    REQUIRE(store.capture(*display, &fallbackName2, 0));
    REQUIRE(fallbackName2 == "shot-0004.png");

    SpiramVector<uint8_t> pngBytes;
    REQUIRE(store.read(savedName1, pngBytes));
    REQUIRE(pngBytes.size() == savedSize1);

    int decW = 0;
    int decH = 0;
    int channels = 0;
    unsigned char *decoded = stbi_load_from_memory(
        pngBytes.data(), static_cast<int>(pngBytes.size()), &decW, &decH, &channels, 1);
    REQUIRE(decoded != nullptr);
    REQUIRE(decW == 256);
    REQUIRE(decH == 256);
    REQUIRE(std::memcmp(decoded, pixels.data(), pixels.size()) == 0);
    stbi_image_free(decoded);

    const auto entries = store.list();
    REQUIRE(entries.size() == 4);
    REQUIRE(entries[0].name == fallbackName2);
    REQUIRE(entries[1].name == fallbackName1);
    REQUIRE(entries[2].name == savedName2);
    REQUIRE(entries[3].name == savedName1);

    REQUIRE(ScreenshotStore::isValidFilename("20250101-120000.png"));
    REQUIRE(ScreenshotStore::isValidFilename("shot-0001.png"));
    REQUIRE(ScreenshotStore::isValidFilename("shot-0001-20250101-120000.png"));
    REQUIRE(ScreenshotStore::isValidFilename("a_b-1.png"));
    REQUIRE_FALSE(ScreenshotStore::isValidFilename(""));
    REQUIRE_FALSE(ScreenshotStore::isValidFilename(".png"));
    REQUIRE_FALSE(ScreenshotStore::isValidFilename("../x.png"));
    REQUIRE_FALSE(ScreenshotStore::isValidFilename("a/b.png"));
    REQUIRE_FALSE(ScreenshotStore::isValidFilename("a\\b.png"));
    REQUIRE_FALSE(ScreenshotStore::isValidFilename(".dot.png"));
    REQUIRE_FALSE(ScreenshotStore::isValidFilename("bad.txt"));

    REQUIRE_FALSE(store.remove("../x.png"));
    REQUIRE(store.remove(savedName2));
    REQUIRE(store.count() == 3);
    REQUIRE(store.removeAll() == 3);
    REQUIRE(store.count() == 0);

    for (size_t i = 0; i < ScreenshotStore::MAX_SCREENSHOTS + 1; i++) {
        REQUIRE(store.capture(*display, nullptr, 0));
    }
    REQUIRE(store.count() == ScreenshotStore::MAX_SCREENSHOTS);
    SpiramVector<uint8_t> prunedBytes;
    REQUIRE_FALSE(store.read("shot-0005.png", prunedBytes));
    REQUIRE(store.read("shot-0006.png", prunedBytes));
    REQUIRE(store.read("shot-0105.png", prunedBytes));

    // Dated capture after clock sync at capacity must prune the oldest dateless file,
    // not the newly saved file.
    std::string savedAfterFull;
    REQUIRE(store.capture(*display, &savedAfterFull, fixedTs));
    REQUIRE(savedAfterFull == "shot-0106-" + expectedBase + ".png");
    REQUIRE(store.count() == ScreenshotStore::MAX_SCREENSHOTS);
    REQUIRE_FALSE(store.read("shot-0006.png", prunedBytes));
    REQUIRE(store.read(savedAfterFull, prunedBytes));
    REQUIRE(store.list().front().name == savedAfterFull);
}

TEST_CASE("DeviceAuth pairing and HMAC challenge-response", "[screenshots]") {
    const std::string tempDir = MakeTempDir();
    PreferencesStore prefs;
    REQUIRE(prefs.begin((tempDir + "/prefs.ini").c_str()));
    prefs.clear();
    defer {
        prefs.clear();
        std::filesystem::remove_all(tempDir);
    };

    DeviceAuth auth(prefs);
    REQUIRE_FALSE(auth.hasPairedKeys());

    const std::string key1 = "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff";
    const std::string key2 = "ffeeddccbbaa99887766554433221100ffeeddccbbaa99887766554433221100";

    std::string err;
    REQUIRE(auth.pair("laptop", key1, &err));
    REQUIRE(auth.hasPairedKeys());
    REQUIRE(auth.pairedLabels() == std::vector<std::string>{"laptop"});

    // Replacing an existing label keeps count at 1 and updates the key.
    REQUIRE(auth.pair("laptop", key2, &err));
    REQUIRE(auth.pairedLabels() == std::vector<std::string>{"laptop"});

    REQUIRE_FALSE(auth.pair("", key1, &err));
    REQUIRE_FALSE(err.empty());
    REQUIRE_FALSE(auth.pair("bad label", key1, &err));
    REQUIRE_FALSE(auth.pair(std::string(DeviceAuth::MAX_LABEL_LENGTH + 1, 'a'), key1, &err));
    REQUIRE_FALSE(auth.pair("shortkey", "00112233", &err));
    REQUIRE_FALSE(auth.pair("nonhex", std::string(32, 'z'), &err));

    REQUIRE(auth.pair("dev-2", key1, &err));
    REQUIRE(auth.pair("dev-3", key1, &err));
    REQUIRE(auth.pair("dev-4", key1, &err));
    REQUIRE_FALSE(auth.pair("dev-5", key1, &err));
    REQUIRE(auth.pairedLabels().size() == DeviceAuth::MAX_PAIRED_KEYS);

    const std::string nonce1 = auth.createChallenge(1000000);
    REQUIRE(nonce1.size() == 32);
    const std::string validSig = DeviceAuth::hmacSha256Hex(key2, "sol-manage:" + nonce1);
    REQUIRE(auth.verifyChallenge("sol-manage", validSig, 2000000));
    // Replay with the same nonce fails immediately.
    REQUIRE_FALSE(auth.verifyChallenge("sol-manage", validSig, 2000001));

    const std::string nonce2 = auth.createChallenge(3000000);
    const std::string wrongScopeSig = DeviceAuth::hmacSha256Hex(key2, "other:" + nonce2);
    REQUIRE_FALSE(auth.verifyChallenge("sol-manage", wrongScopeSig, 3000100));

    const std::string nonce3 = auth.createChallenge(4000000);
    REQUIRE_FALSE(auth.verifyChallenge("sol-manage", std::string(64, '0'), 4000100));

    const std::string nonce4 = auth.createChallenge(5000000);
    const std::string validSig4 = DeviceAuth::hmacSha256Hex(key2, "sol-manage:" + nonce4);
    REQUIRE_FALSE(auth.verifyChallenge("sol-manage", validSig4,
                                       5000000 + DeviceAuth::CHALLENGE_LIFETIME_US + 1));

    REQUIRE(auth.unpair("laptop") == 1);
    REQUIRE(auth.pairedLabels().size() == 3);
    REQUIRE(auth.unpair("") == 3);
    REQUIRE_FALSE(auth.hasPairedKeys());
}

TEST_CASE("ScreenshotProtocol auth, transfer, capture, delete, and disconnect", "[screenshots]") {
    const std::string tempDir = MakeTempDir();
    PosixFileSystem fs(tempDir);
    REQUIRE(fs.begin());
    PreferencesStore prefs;
    REQUIRE(prefs.begin((tempDir + "/prefs.ini").c_str()));
    prefs.clear();

    defer {
        prefs.clear();
        std::filesystem::remove_all(tempDir);
    };

    ScreenshotStore store(fs);
    DeviceAuth auth(prefs);
    const std::string keyHex = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    REQUIRE(auth.pair("browser", keyHex));

    auto display = createDisplay();
    display->fillScreen(display->bg);
    display->fillRect(40, 40, 80, 80, display->fg);
    display->updateDisplay(DisplaySystem::UpdateType::FULL, false);

    std::string initialName;
    REQUIRE(store.capture(*display, &initialName, 0));

    ScreenshotProtocol protocol(
        auth, store,
        []() {
        return ScreenshotProtocol::DeviceInfo{
            .serial = "SOL-TEST-001",
            .version = "1.2.3",
            .git = "deadbeef",
            .freeSpace = "1024",
        };
        },
        [&store, &display](std::string *savedName, size_t *savedSize) -> bool {
            return store.capture(*display, savedName, 0, savedSize);
        });

    // Commands before auth fail with ERR UNAUTH.
    auto unauthResp = CollectProtocolResponse(protocol, 1, "LIST");
    REQUIRE(unauthResp.texts == std::vector<std::string>{"ERR UNAUTH"});

    // Authenticate with NONCE -> AUTH.
    auto nonceResp = CollectProtocolResponse(protocol, 1, "NONCE");
    REQUIRE(nonceResp.texts.size() == 1);
    REQUIRE(nonceResp.texts[0].rfind("NONCE ", 0) == 0);
    const std::string nonce = nonceResp.texts[0].substr(6);
    const std::string sig = DeviceAuth::hmacSha256Hex(keyHex, "sol-manage:" + nonce);

    auto authResp = CollectProtocolResponse(protocol, 1, "AUTH " + sig);
    REQUIRE(authResp.texts == std::vector<std::string>{"AUTH OK"});
    REQUIRE(protocol.isAuthenticated());

    // INFO returns JSON metadata including screenshot count.
    auto infoResp = CollectProtocolResponse(protocol, 1, "INFO");
    REQUIRE(infoResp.texts.size() == 1);
    REQUIRE(infoResp.texts[0].rfind("INFO ", 0) == 0);
    DynamicJsonDocument doc(512);
    REQUIRE(deserializeJson(doc, infoResp.texts[0].substr(5)) == DeserializationError::Ok);
    REQUIRE(doc["serial"] == "SOL-TEST-001");
    REQUIRE(doc["version"] == "1.2.3");
    REQUIRE(doc["git"] == "deadbeef");
    REQUIRE(doc["free_space"] == "1024");
    REQUIRE(doc["screenshots"] == 1);

    // LIST enumerates stored screenshots.
    auto listResp = CollectProtocolResponse(protocol, 1, "LIST");
    REQUIRE(listResp.texts.size() == 3);
    REQUIRE(listResp.texts[0] == "LIST_START 1");
    REQUIRE(listResp.texts[1].rfind("LIST_ITEM " + initialName + " ", 0) == 0);
    REQUIRE(listResp.texts[2] == "LIST_END");

    // GET transfers PNG in 64-byte MTU chunks with 4-byte LE offsets + SHA-256 verification.
    SpiramVector<uint8_t> expectedPng;
    REQUIRE(store.read(initialName, expectedPng));
    const std::string expectedSha = CalculateBufferHash(expectedPng.data(), expectedPng.size());

    auto getResp = CollectProtocolResponse(protocol, 1, "GET " + initialName, 64);
    REQUIRE(getResp.texts.size() == 2);
    REQUIRE(getResp.texts[0] == "DATA_START " + initialName + " " +
                                    std::to_string(expectedPng.size()) + " " + expectedSha);
    REQUIRE(getResp.texts[1] == "DATA_END " + initialName + " " +
                                    std::to_string(expectedPng.size()) + " " + expectedSha);
    REQUIRE(getResp.binaries.size() > 1);

    std::vector<uint8_t> reassembled(expectedPng.size(), 0);
    std::vector<bool> seen(expectedPng.size(), false);
    size_t receivedBytes = 0;
    for (const auto &frame : getResp.binaries) {
        REQUIRE(frame.size() > ScreenshotProtocol::BINARY_HEADER_SIZE);
        REQUIRE(frame.size() <= 64);
        const uint32_t offset =
            static_cast<uint32_t>(frame[1]) | (static_cast<uint32_t>(frame[2]) << 8U) |
            (static_cast<uint32_t>(frame[3]) << 16U) | (static_cast<uint32_t>(frame[4]) << 24U);
        const size_t payloadLen = frame.size() - ScreenshotProtocol::BINARY_HEADER_SIZE;
        REQUIRE(offset + payloadLen <= reassembled.size());
        for (size_t i = 0; i < payloadLen; i++) {
            REQUIRE_FALSE(seen[offset + i]);
            seen[offset + i] = true;
            reassembled[offset + i] = frame[ScreenshotProtocol::BINARY_HEADER_SIZE + i];
        }
        receivedBytes += payloadLen;
    }
    REQUIRE(receivedBytes == expectedPng.size());
    REQUIRE(CalculateBufferHash(reassembled.data(), reassembled.size()) == expectedSha);
    REQUIRE(std::memcmp(reassembled.data(), expectedPng.data(), expectedPng.size()) == 0);

    // Invalid / missing filenames return protocol errors.
    REQUIRE(CollectProtocolResponse(protocol, 1, "GET ../secret.png").texts ==
            std::vector<std::string>{"ERR INVALID_NAME"});
    REQUIRE(CollectProtocolResponse(protocol, 1, "GET missing.png").texts ==
            std::vector<std::string>{"ERR NOT_FOUND"});

    // CAPTURE creates a second screenshot.
    auto captureResp = CollectProtocolResponse(protocol, 1, "CAPTURE");
    REQUIRE(captureResp.texts.size() == 1);
    REQUIRE(captureResp.texts[0].rfind("CAPTURE OK shot-000002.png ", 0) == 0);
    REQUIRE(store.count() == 2);

    // DEL deletes one screenshot, DEL_ALL deletes the remaining.
    REQUIRE(CollectProtocolResponse(protocol, 1, "DEL " + initialName).texts ==
            std::vector<std::string>{"DEL OK " + initialName});
    REQUIRE(store.count() == 1);
    REQUIRE(CollectProtocolResponse(protocol, 1, "DEL_ALL").texts ==
            std::vector<std::string>{"DEL_ALL OK 1"});
    REQUIRE(store.count() == 0);

    // Unpairing a key revokes live authentication via callback.
    auth.setKeysRevokedCallback([&protocol]() { protocol.onDisconnect(); });
    REQUIRE(auth.unpair("browser") == 1);
    REQUIRE_FALSE(protocol.isAuthenticated());
    REQUIRE(CollectProtocolResponse(protocol, 1, "LIST").texts ==
            std::vector<std::string>{"ERR UNAUTH"});

    // Re-pair, re-authenticate, and verify disconnect revokes authentication immediately.
    REQUIRE(auth.pair("browser", keyHex));
    auto nonceResp2 = CollectProtocolResponse(protocol, 2, "NONCE");
    REQUIRE(nonceResp2.texts.size() == 1);
    const std::string nonce2 = nonceResp2.texts[0].substr(6);
    const std::string sig2 = DeviceAuth::hmacSha256Hex(keyHex, "sol-manage:" + nonce2);
    REQUIRE(CollectProtocolResponse(protocol, 2, "AUTH " + sig2).texts ==
            std::vector<std::string>{"AUTH OK"});
    REQUIRE(protocol.isAuthenticated());

    protocol.onDisconnect();
    REQUIRE_FALSE(protocol.isAuthenticated());
    REQUIRE(CollectProtocolResponse(protocol, 2, "LIST").texts ==
            std::vector<std::string>{"ERR UNAUTH"});
}
