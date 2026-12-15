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

#include "DisplayUtil.hpp"
#include "Inputs/RemoteInput.hpp"
#include "Inputs/SimultaneousPressDetector.hpp"
#include "Inputs/TurnTouch.hpp"
#include "Storage/PosixFileSystem.hpp"
#include "Storage/PreferencesStore.hpp"
#include "Storage/ScreenshotStore.hpp"
#include "UI/MsgPopup.hpp"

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

TEST_CASE("SimultaneousPressDetector disabled bypasses hold", "[screenshots]") {
    SimultaneousPressDetector detector;
    std::vector<RemoteCommand> delivered;
    detector.setHeldPressCallback([&delivered](RemoteCommand cmd) { delivered.push_back(cmd); });

    // When disabled, LEFT and RIGHT pass through immediately without waiting
    // for the 100ms chord window or pairing into SCREENSHOT.
    REQUIRE(detector.feed(RemoteCommand::LEFT, 1000, false) == RemoteCommand::LEFT);
    REQUIRE(detector.flush(1000 + SimultaneousPressDetector::PRESS_WINDOW_MS) ==
            RemoteCommand::NONE);
    REQUIRE(detector.feed(RemoteCommand::RIGHT, 1001, false) == RemoteCommand::RIGHT);
    REQUIRE(detector.flush(1001 + SimultaneousPressDetector::PRESS_WINDOW_MS) ==
            RemoteCommand::NONE);
    REQUIRE(delivered.empty());

    // Combined hardware SCREENSHOT code passes through untouched (RootUI gates it).
    REQUIRE(detector.feed(RemoteCommand::SCREENSHOT, 2000, false) == RemoteCommand::SCREENSHOT);

    // If a press was held while enabled and the setting is disabled before the
    // next press arrives, the held press is flushed in order before returning the
    // new press.
    REQUIRE(detector.feed(RemoteCommand::LEFT, 3000, true) == RemoteCommand::NONE);
    REQUIRE(detector.feed(RemoteCommand::RIGHT, 3010, false) == RemoteCommand::RIGHT);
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

TEST_CASE("MsgPopup preserves background screen on render", "[screenshots]") {
    auto display = createDisplay();

    // Before any frame is displayed, copyCurrentScreenToFrameBuffer() should report false.
    REQUIRE_FALSE(display->copyCurrentScreenToFrameBuffer());

    auto checkModalOverlay = [&](bool darkMode) {
        display->invertDisplay(darkMode);
        display->fillScreen(display->fg);
        display->updateDisplay(DisplaySystem::UpdateType::FULL);

        MsgPopup popup(*display, "Screenshot saved");
        popup.render(*display);

        SpiramVector<uint8_t> pixels;
        uint16_t width = 0;
        uint16_t height = 0;
        REQUIRE(display->copyCurrentScreenGrayscale(pixels, width, height));
        REQUIRE(width == 256);
        REQUIRE(height == 256);

        const uint8_t expectedBg = darkMode ? 0x00 : 0xFF;
        const uint8_t expectedFg = darkMode ? 0xFF : 0x00;

        // Corners outside the centered modal must retain the background (fg) content.
        REQUIRE(pixels[10U * width + 10U] == expectedFg);
        REQUIRE(pixels[245U * width + 245U] == expectedFg);

        // Inside the centered modal area, the opaque background fill must cover the fg backdrop
        // while still rendering fg border/text pixels.
        bool sawBg = false;
        bool sawFg = false;
        for (uint16_t y = height / 2 - 20; y <= height / 2 + 20; y++) {
            for (uint16_t x = width / 2 - 40; x <= width / 2 + 40; x++) {
                const uint8_t px = pixels[static_cast<size_t>(y) * width + x];
                if (px == expectedBg) {
                    sawBg = true;
                } else if (px == expectedFg) {
                    sawFg = true;
                }
            }
        }
        REQUIRE(sawBg);
        REQUIRE(sawFg);
    };

    SECTION("Light mode") { checkModalOverlay(false); }
    SECTION("Dark mode") { checkModalOverlay(true); }
}
