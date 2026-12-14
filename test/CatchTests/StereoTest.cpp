#include <Defer/Defer.hpp>
#include <algorithm>
#include <array>
#include <catch_amalgamated.hpp>
#include <filesystem>
#include <unistd.h>
#include <vector>

#include "DisplayUtil.hpp"
#include "Displays/EinkUpdate.hpp"
#include "Misc/PowerManager.hpp"
#include "Storage/PosixFileSystem.hpp"
#include "UI/ChargingScreen.hpp"
#include "UI/Menu/GenericSettingsMenuScreen.hpp"
#include "UI/Menu/MenuItemSingleLine.hpp"
#include "UI/MsgPopup.hpp"
#include "UI/OverTempScreen.hpp"
#include "UI/PowerDepletedScreen.hpp"
#include "UI/RootUI.hpp"

extern Telemetry telemetry;
extern int FakeEinkET013TT1ParticleMovement;
extern PowerManager powerManager;

TEST_CASE("Scoped scanline source settings mask individual boundary pixels", "[stereo]") {
    const Frame regular{NOCHG, WHITE, BLACK, NOCHG};
    const Frame alternate{BLACK, BLACK, WHITE, WHITE};
    std::array<uint8_t, 256> lut{}, altLut{};
    regular.makeLUT(&lut);
    alternate.makeLUT(&altLut);
    std::array<uint8_t, CONFIG_DISPLAY_WIDTH / 16> old{}, next{};
    std::array<uint8_t, CONFIG_DISPLAY_WIDTH / 8> source{};
    for (size_t i = 0; i < old.size(); ++i) {
        old[i] = static_cast<uint8_t>(i * 17);
        next[i] = static_cast<uint8_t>(~old[i]);
    }
    for (int left = 88; left < 96; ++left) {
        for (int right = 120; right < 136; ++right) {
            EinkBox box{left, right, 20, 22};
            for (int y : {19, 20, 21, 22}) {
                for (int xStart : {0, CONFIG_DISPLAY_WIDTH / 2}) {
                    eink::FillSourceData(source.data(), next.data(), old.data(), lut, altLut, box,
                                         xStart, y);
                    for (int x = 0; x < CONFIG_DISPLAY_WIDTH / 2; ++x) {
                        int oldPixel = (old[x / 8] >> (7 - x % 8)) & 1;
                        int newPixel = (next[x / 8] >> (7 - x % 8)) & 1;
                        auto expected = (box.contains(x + xStart, y) ? alternate : regular)
                                            .getSetting(oldPixel, newPixel);
                        CHECK(((source[x / 4] >> (6 - 2 * (x % 4))) & 3) == expected);
                    }
                }
            }
        }
    }
    std::array<uint8_t, CONFIG_DISPLAY_WIDTH * CONFIG_DISPLAY_HEIGHT / 8> history{}, submitted{};
    history.fill(0x55);
    submitted.fill(0xAA);
    for (bool inside : {false, true}) {
        auto previous = history;
        EinkBox box{90, 123, 20, 22};
        eink::UpdateBufferHistory(previous.data(), submitted.data(),
                                  inside ? BC_WAVEFORM_NONE : BC_REGULAR_EINK_10_13C_WAVEFORM_AU4,
                                  inside ? BC_REGULAR_EINK_10_13C_WAVEFORM_AU4 : BC_WAVEFORM_NONE,
                                  box);
        for (int y = 0; y < CONFIG_DISPLAY_HEIGHT; ++y) {
            for (int x = 0; x < CONFIG_DISPLAY_WIDTH; ++x) {
                int index = (y * CONFIG_DISPLAY_WIDTH + x) / 8;
                int mask = 0x80 >> (x % 8);
                auto expected = box.contains(x, y) == inside ? submitted[index] : history[index];
                CHECK((previous[index] & mask) == (expected & mask));
            }
        }
    }
}

TEST_CASE("Scoped no-op updates retain history for a subsequent erase", "[stereo]") {
    auto display = createDisplay();
    bool skipWaveform = GENERATE(false, true);
    display->setSkipWaveform(skipWaveform);
    REQUIRE(display->setStereoEnabled(true));
    display->drawForEachEye([&](ScreenSide eye) {
        display->fillRect(eye == ScreenSide::Left ? 20 : 30, 20, 1, 1, display->fg);
    });
    display->updateDisplay(DisplaySystem::UpdateType::FULL);
    display->fillRect(100, 100, 1, 1, display->fg);
    display->updateDisplay(DisplaySystem::UpdateType::FAST_INDICATOR, true, 0,
                           DisplaySystem::UpdateType::UNSPECIFIED, ScreenSide::Both,
                           {{90, 90}, {33, 30}});
    CHECK(display->buffer()[20 * CONFIG_DISPLAY_WIDTH + 20] == 0);
    CHECK(display->rightBuffer()[20 * CONFIG_DISPLAY_WIDTH + 30] == 0);
    display->updateDisplay(DisplaySystem::UpdateType::FAST_INDICATOR);
    CHECK(display->buffer()[20 * CONFIG_DISPLAY_WIDTH + 20] ==
          (skipWaveform ? 255 : 3 * FakeEinkET013TT1ParticleMovement));
    CHECK(display->rightBuffer()[20 * CONFIG_DISPLAY_WIDTH + 30] ==
          (skipWaveform ? 255 : 3 * FakeEinkET013TT1ParticleMovement));
}

TEST_CASE("Full refresh restores the whole screen even with a popup rectangle", "[stereo]") {
    auto display = createDisplay();
    display->setSkipWaveform(false);
    display->updateDisplay(DisplaySystem::UpdateType::FULL);
    display->fillRect(20, 20, 1, 1, display->fg);
    display->updateDisplay(DisplaySystem::UpdateType::FAST_INDICATOR, false);
    constexpr int index = 20 * CONFIG_DISPLAY_WIDTH + 20;
    auto before = display->buffer()[index];
    REQUIRE(before > 0);
    REQUIRE(before < 255);
    display->fillRect(100, 100, 1, 1, display->fg);
    display->updateDisplay(DisplaySystem::UpdateType::FULL, false, 0,
                           DisplaySystem::UpdateType::UNSPECIFIED, ScreenSide::Both,
                           {{90, 90}, {30, 30}});
    CHECK(display->buffer()[index] == 0);
    CHECK(display->rightBuffer()[index] == 0);
    CHECK(display->buffer()[100 * CONFIG_DISPLAY_WIDTH + 100] == 0);
    display->clearDisplay();
    display->updateDisplay(DisplaySystem::UpdateType::FULL, false, 0,
                           DisplaySystem::UpdateType::UNSPECIFIED, ScreenSide::Both,
                           {{90, 90}, {30, 30}});
    CHECK(display->buffer()[index] == 0);
}

TEST_CASE("Global depth scopes each eye independently without erasing background", "[stereo]") {
    auto display = createDisplay();
    int rotation = GENERATE(0, 1, 2, 3);
    int depth = GENERATE(-64, 64);
    bool skipWaveform = GENERATE(false, true);
    display->setSkipWaveform(skipWaveform);
    display->setRotation(rotation);
    REQUIRE(display->setStereoDisparity(depth));
    for (int x : {70, 140}) {
        display->fillRect(x, 60, 1, 1, display->fg);
    }
    display->updateDisplay(DisplaySystem::UpdateType::FULL);
    constexpr int pixels = CONFIG_DISPLAY_WIDTH * CONFIG_DISPLAY_HEIGHT;
    std::vector<uint8_t> leftBefore(display->buffer().get(), display->buffer().get() + pixels);
    std::vector<uint8_t> rightBefore(display->rightBuffer().get(),
                                     display->rightBuffer().get() + pixels);
    display->fillRect(100, 60, 1, 1, display->fg);
    display->updateDisplay(DisplaySystem::UpdateType::FAST_INDICATOR, true, 0,
                           DisplaySystem::UpdateType::UNSPECIFIED, ScreenSide::Both,
                           {{90, 59}, {30, 3}});
    for (auto eye : {ScreenSide::Left, ScreenSide::Right}) {
        auto *output =
            eye == ScreenSide::Left ? display->buffer().get() : display->rightBuffer().get();
        const auto &before = eye == ScreenSide::Left ? leftBefore : rightBefore;
        int changes = 0;
        for (int y = 0; y < CONFIG_DISPLAY_HEIGHT; ++y) {
            for (int x = 0; x < CONFIG_DISPLAY_WIDTH; ++x) {
                int logicalX = x;
                int logicalY = y;
                switch (rotation) {
                case 1:
                    logicalX = y;
                    logicalY = CONFIG_DISPLAY_WIDTH - 1 - x;
                    break;
                case 2:
                    logicalX = CONFIG_DISPLAY_WIDTH - 1 - x;
                    logicalY = CONFIG_DISPLAY_HEIGHT - 1 - y;
                    break;
                case 3:
                    logicalX = CONFIG_DISPLAY_HEIGHT - 1 - y;
                    logicalY = x;
                    break;
                default:
                    break;
                }
                logicalX -= DisplaySystem::eyeShift(eye, depth);
                int index = y * CONFIG_DISPLAY_WIDTH + x;
                if (logicalX < 90 || logicalX >= 120 || logicalY < 59 || logicalY >= 62) {
                    CHECK(output[index] == before[index]);
                } else {
                    changes += output[index] != before[index];
                }
            }
        }
        CHECK(changes > 0);
    }
}

TEST_CASE("Scoped selection bounds follow rotation and global depth", "[stereo]") {
    auto display = createDisplay();
    int rotation = GENERATE(0, 1, 2, 3);
    int depth = GENERATE(0, 4, -4);
    display->setSkipWaveform(false);
    display->setRotation(rotation);
    REQUIRE(display->setStereoDisparity(depth));
    display->fillRect(20, 30, 1, 1, display->fg);
    display->updateDisplay(DisplaySystem::UpdateType::FULL);
    display->fillRect(91, 60, 31, 7, display->fg);
    display->updateDisplay(DisplaySystem::UpdateType::FAST_INDICATOR, true, 0,
                           DisplaySystem::UpdateType::UNSPECIFIED, ScreenSide::Both,
                           {{90, 59}, {33, 9}});
    for (auto eye : {ScreenSide::Left, ScreenSide::Right}) {
        auto *output =
            eye == ScreenSide::Left ? display->buffer().get() : display->rightBuffer().get();
        for (auto point : {SolPoint{20, 30}, SolPoint{91, 60}, SolPoint{121, 66}}) {
            int x = point.x + DisplaySystem::eyeShift(eye, depth);
            int y = point.y;
            switch (rotation) {
            case 1:
                std::swap(x, y);
                x = CONFIG_DISPLAY_WIDTH - 1 - x;
                break;
            case 2:
                x = CONFIG_DISPLAY_WIDTH - 1 - x;
                y = CONFIG_DISPLAY_HEIGHT - 1 - y;
                break;
            case 3:
                std::swap(x, y);
                y = CONFIG_DISPLAY_HEIGHT - 1 - y;
                break;
            default:
                break;
            }
            CHECK(output[y * CONFIG_DISPLAY_WIDTH + x] ==
                  (point.x == 20 ? 0 : 255 - 3 * FakeEinkET013TT1ParticleMovement));
        }
    }
}

TEST_CASE("eyeShift splits disparity between the eyes", "[stereo]") {
    for (int disparity = -5; disparity <= 5; disparity++) {
        CAPTURE(disparity);
        CHECK(DisplaySystem::eyeShift(ScreenSide::Left, disparity) -
                  DisplaySystem::eyeShift(ScreenSide::Right, disparity) ==
              disparity);
        CHECK(DisplaySystem::eyeShift(ScreenSide::Both, disparity) == 0);
    }
}

TEST_CASE("Global stereo offsets output without changing drawing canvases", "[stereo]") {
    auto display = createDisplay();
    bool darkMode = GENERATE(false, true);
    display->invertDisplay(darkMode);
    uint8_t foregroundPixel = darkMode ? 255 : 0;
    auto *canvas = display->gfxClass();
    canvas->drawPixel(20, 30, display->fg);
    canvas->drawPixel(0, 30, display->fg);
    canvas->drawPixel(CONFIG_DISPLAY_WIDTH - 1, 30, display->fg);
    for (int depth = -DisplaySystem::MAX_STEREO_DISPARITY;
         depth <= DisplaySystem::MAX_STEREO_DISPARITY; ++depth) {
        CAPTURE(depth, darkMode);
        REQUIRE(display->setStereoDisparity(depth));
        REQUIRE_FALSE(display->stereoEnabled());
        CHECK(display->stereoDisparity() == depth);
        for (int repeat = 0; repeat < 2; ++repeat) {
            display->updateDisplay(DisplaySystem::UpdateType::FULL, false);
            for (int x = 0; x < CONFIG_DISPLAY_WIDTH; ++x) {
                auto checkEye = [&](ScreenSide eye, const uint8_t *output) {
                    int sourceX = x - DisplaySystem::eyeShift(eye, depth);
                    bool foreground =
                        sourceX == 0 || sourceX == 20 || sourceX == CONFIG_DISPLAY_WIDTH - 1;
                    CHECK(output[30 * CONFIG_DISPLAY_WIDTH + x] ==
                          ((foreground ? display->fg : display->bg) != 0 ? 255 : 0));
                };
                checkEye(ScreenSide::Left, display->buffer().get());
                checkEye(ScreenSide::Right, display->rightBuffer().get());
            }
        }
        CHECK(canvas == display->gfxClass());
    }
    REQUIRE(display->setStereoDisparity(2));
    REQUIRE(display->setStereoEnabled(true));
    display->setDrawEye(ScreenSide::Right);
    display->fillRect(20, 30, 1, 1, display->bg);
    display->fillRect(40, 30, 1, 1, display->fg);
    display->setDrawEye(ScreenSide::Left);
    display->updateDisplay(DisplaySystem::UpdateType::FULL, false);
    CHECK(display->buffer()[30 * CONFIG_DISPLAY_WIDTH + 21] == foregroundPixel);
    CHECK(display->rightBuffer()[30 * CONFIG_DISPLAY_WIDTH + 19] == (display->bg != 0 ? 255 : 0));
    CHECK(display->rightBuffer()[30 * CONFIG_DISPLAY_WIDTH + 39] == foregroundPixel);
    display->setStereoEnabled(false);
    CHECK(display->stereoDisparity() == 2);
    REQUIRE(display->setStereoDisparity(0));
    display->updateDisplay(DisplaySystem::UpdateType::FULL, false);
    CHECK(display->buffer()[30 * CONFIG_DISPLAY_WIDTH + 20] == foregroundPixel);
    CHECK(display->rightBuffer()[30 * CONFIG_DISPLAY_WIDTH + 20] == foregroundPixel);
}

TEST_CASE("Global stereo follows screen rotation", "[stereo]") {
    auto display = createDisplay();
    int rotation = GENERATE(0, 1, 2, 3);
    display->setRotation(rotation);
    display->fillRect(20, 30, 1, 1, display->fg);
    REQUIRE(display->setStereoDisparity(2));
    display->updateDisplay(DisplaySystem::UpdateType::FULL);
    for (auto eye : {ScreenSide::Left, ScreenSide::Right}) {
        int x = 20 + DisplaySystem::eyeShift(eye, 2);
        int y = 30;
        switch (rotation) {
        case 1:
            std::swap(x, y);
            x = CONFIG_DISPLAY_WIDTH - 1 - x;
            break;
        case 2:
            x = CONFIG_DISPLAY_WIDTH - 1 - x;
            y = CONFIG_DISPLAY_HEIGHT - 1 - y;
            break;
        case 3:
            std::swap(x, y);
            y = CONFIG_DISPLAY_HEIGHT - 1 - y;
            break;
        default:
            break;
        }
        auto *output =
            eye == ScreenSide::Left ? display->buffer().get() : display->rightBuffer().get();
        CHECK(output[y * CONFIG_DISPLAY_WIDTH + x] == display->fg);
    }
}

TEST_CASE("Scoped fast indicator updates leave the background alone", "[stereo]") {
    auto display = createDisplay();
    int depth = GENERATE(0, -2, 2);
    REQUIRE(display->setStereoDisparity(depth));
    display->fillRect(20, 20, 1, 1, display->fg);
    display->updateDisplay(DisplaySystem::UpdateType::FULL);
    for (int repeat = 0; repeat < 5; ++repeat) {
        display->fillRect(100, 100, 10, 10, display->fg);
        display->updateDisplay(DisplaySystem::UpdateType::FAST_INDICATOR, true, 0,
                               DisplaySystem::UpdateType::UNSPECIFIED, ScreenSide::Both,
                               {{90, 90}, {30, 30}});
        for (auto eye : {ScreenSide::Left, ScreenSide::Right}) {
            int shift = DisplaySystem::eyeShift(eye, depth);
            auto *output =
                eye == ScreenSide::Left ? display->buffer().get() : display->rightBuffer().get();
            CHECK(output[20 * CONFIG_DISPLAY_WIDTH + 20 + shift] == display->fg);
            CHECK(output[100 * CONFIG_DISPLAY_WIDTH + 100 + shift] == display->fg);
        }
    }
}

TEST_CASE("Scoped indicator waveforms preserve faded background particles", "[stereo]") {
    auto display = createDisplay();
    display->setSkipWaveform(false);
    bool darkMode = GENERATE(false, true);
    display->invertDisplay(darkMode);
    display->fillRect(20, 20, 1, 1, display->fg);
    display->updateDisplay(DisplaySystem::UpdateType::FULL);
    display->fillRect(100, 100, 10, 10, display->fg);
    display->updateDisplay(DisplaySystem::UpdateType::FAST_INDICATOR);
    auto faded = display->buffer()[20 * CONFIG_DISPLAY_WIDTH + 20];
    CHECK(faded > 0);
    CHECK(faded < 255);
    for (int repeat = 0; repeat < 4; ++repeat) {
        display->fillRect(100 + repeat, 100, 10, 10, display->fg);
        display->updateDisplay(DisplaySystem::UpdateType::FAST_INDICATOR, true, 0,
                               DisplaySystem::UpdateType::UNSPECIFIED, ScreenSide::Both,
                               {{90, 90}, {30, 30}});
        CHECK(display->buffer()[20 * CONFIG_DISPLAY_WIDTH + 20] == faded);
        CHECK(display->rightBuffer()[20 * CONFIG_DISPLAY_WIDTH + 20] == faded);
    }
}

TEST_CASE("DisplayEinkET013TT1 preserves canvas contents when stereo is enabled", "[stereo]") {
    auto display = createDisplay();
    REQUIRE(display->supportsStereo());

    display->gfxClass()->drawPixel(10, 20, display->fg);
    display->gfxClass()->drawPixel(50, 60, display->fg);
    auto *monoCanvas = display->gfxClass();

    // Enable stereo
    REQUIRE(display->setStereoEnabled(true));
    REQUIRE(display->stereoEnabled());
    display->updateDisplay(DisplaySystem::UpdateType::FULL, false);

    size_t size = CONFIG_DISPLAY_WIDTH * CONFIG_DISPLAY_HEIGHT;
    CHECK(display->buffer()[20 * CONFIG_DISPLAY_WIDTH + 10] == 0);
    CHECK(display->buffer()[60 * CONFIG_DISPLAY_WIDTH + 50] == 0);
    CHECK(std::equal(display->buffer().get(), display->buffer().get() + size,
                     display->rightBuffer().get()));

    // Drawing to right eye affects only right canvas
    display->setDrawEye(ScreenSide::Right);
    CHECK(display->gfxClass() != monoCanvas);
    display->gfxClass()->drawPixel(30, 40, display->fg);
    display->updateDisplay(DisplaySystem::UpdateType::FULL, false);

    CHECK(display->buffer()[40 * CONFIG_DISPLAY_WIDTH + 30] == 255);
    CHECK(display->rightBuffer()[40 * CONFIG_DISPLAY_WIDTH + 30] == 0);
    CHECK_FALSE(std::equal(display->buffer().get(), display->buffer().get() + size,
                           display->rightBuffer().get()));

    display->setStereoEnabled(false);
    REQUIRE_FALSE(display->stereoEnabled());
    CHECK(display->gfxClass() == monoCanvas);
}

TEST_CASE("clearScreen clears both eyes when stereo is enabled", "[stereo]") {
    auto display = createDisplay();
    REQUIRE(display->setStereoEnabled(true));

    display->setDrawEye(ScreenSide::Left);
    display->gfxClass()->drawPixel(10, 20, display->fg);
    display->setDrawEye(ScreenSide::Right);
    display->gfxClass()->drawPixel(30, 40, display->fg);
    display->setDrawEye(ScreenSide::Left);

    display->clearScreen();

    size_t size = CONFIG_DISPLAY_WIDTH * CONFIG_DISPLAY_HEIGHT;
    CHECK(std::all_of(display->buffer().get(), display->buffer().get() + size,
                      [](uint8_t px) { return px == 255; }));
    CHECK(std::all_of(display->rightBuffer().get(), display->rightBuffer().get() + size,
                      [](uint8_t px) { return px == 255; }));
}

TEST_CASE("drawForEachEye restores draw eye for nested callbacks", "[stereo]") {
    auto display = createDisplay();
    REQUIRE(display->setStereoEnabled(true));
    display->setDrawEye(ScreenSide::Right);

    display->drawForEachEye([&](ScreenSide outerEye) {
        if (outerEye == ScreenSide::Left) {
            display->gfxClass()->drawPixel(10, 10, display->fg);
        } else {
            display->gfxClass()->drawPixel(20, 20, display->fg);
        }

        display->drawForEachEye([&](ScreenSide innerEye) {
            if (innerEye == ScreenSide::Left) {
                display->gfxClass()->drawPixel(30, 30, display->fg);
            } else {
                display->gfxClass()->drawPixel(40, 40, display->fg);
            }
        });

        CHECK(display->drawEye() == outerEye);
        if (outerEye == ScreenSide::Left) {
            display->gfxClass()->drawPixel(15, 15, display->fg);
        } else {
            display->gfxClass()->drawPixel(25, 25, display->fg);
        }
    });

    CHECK(display->drawEye() == ScreenSide::Right);
    display->updateDisplay(DisplaySystem::UpdateType::FULL, false);

    auto leftPx = [&](int x, int y) { return display->buffer()[y * CONFIG_DISPLAY_WIDTH + x]; };
    auto rightPx = [&](int x, int y) {
        return display->rightBuffer()[y * CONFIG_DISPLAY_WIDTH + x];
    };

    CHECK(leftPx(10, 10) == 0);
    CHECK(leftPx(15, 15) == 0);
    CHECK(leftPx(30, 30) == 0);
    CHECK(leftPx(20, 20) == 255);
    CHECK(leftPx(25, 25) == 255);
    CHECK(leftPx(40, 40) == 255);

    CHECK(rightPx(20, 20) == 0);
    CHECK(rightPx(25, 25) == 0);
    CHECK(rightPx(40, 40) == 0);
    CHECK(rightPx(10, 10) == 255);
    CHECK(rightPx(15, 15) == 255);
    CHECK(rightPx(30, 30) == 255);
}

TEST_CASE("invertDisplay clears both stereo canvases", "[stereo]") {
    auto display = createDisplay();
    REQUIRE(display->setStereoEnabled(true));

    display->invertDisplay(true);
    display->updateDisplay(DisplaySystem::UpdateType::FULL, false);

    size_t size = CONFIG_DISPLAY_WIDTH * CONFIG_DISPLAY_HEIGHT;
    CHECK(std::all_of(display->buffer().get(), display->buffer().get() + size,
                      [](uint8_t px) { return px == 0; }));
    CHECK(std::all_of(display->rightBuffer().get(), display->rightBuffer().get() + size,
                      [](uint8_t px) { return px == 0; }));

    display->invertDisplay(false);
    display->updateDisplay(DisplaySystem::UpdateType::FULL, false);

    CHECK(std::all_of(display->buffer().get(), display->buffer().get() + size,
                      [](uint8_t px) { return px == 255; }));
    CHECK(std::all_of(display->rightBuffer().get(), display->rightBuffer().get() + size,
                      [](uint8_t px) { return px == 255; }));
}

TEST_CASE("drawForEachEye stops if stereo is disabled mid-iteration", "[stereo]") {
    auto display = createDisplay();
    REQUIRE(display->setStereoEnabled(true));

    int callCount = 0;
    ScreenSide calledEye = ScreenSide::Both;
    display->drawForEachEye([&](ScreenSide eye) {
        callCount++;
        calledEye = eye;
        REQUIRE(display->setStereoEnabled(false) == false);
    });

    CHECK(callCount == 1);
    CHECK(calledEye == ScreenSide::Left);
    CHECK_FALSE(display->stereoEnabled());
}

TEST_CASE("Power status bitmaps render identically into both stereo eyes", "[stereo]") {
    auto display = createDisplay();
    PreferencesStore prefs;
    REQUIRE(prefs.begin(""));
    std::array<std::shared_ptr<Screen>, 3> screens{std::make_shared<ChargingScreen>(prefs),
                                                   std::make_shared<OverTempScreen>(),
                                                   std::make_shared<PowerDepletedScreen>()};
    REQUIRE(display->setStereoEnabled(true));
    for (const auto &screen : screens) {
        display->drawForEachEye([&](ScreenSide eye) {
            display->fillScreen(eye == ScreenSide::Left ? display->fg : display->bg);
        });
        screen->render(*display);
        auto *left = display->buffer().get();
        auto *right = display->rightBuffer().get();
        constexpr int pixels = CONFIG_DISPLAY_WIDTH * CONFIG_DISPLAY_HEIGHT;
        CHECK(std::equal(left, left + pixels, right));
        CHECK(std::any_of(left, left + pixels, [](uint8_t pixel) { return pixel == 0; }));
        CHECK(std::any_of(left, left + pixels, [](uint8_t pixel) { return pixel == 255; }));
    }
}

TEST_CASE("Root overlays draw in both eyes and restore clean parent screens", "[stereo]") {
    auto display = createDisplay();
    PreferencesStore prefs;
    REQUIRE(prefs.begin(""));
    RootUI root(*display, prefs, powerManager, telemetry, nullptr);
    auto menu = std::make_shared<GenericSettingsMenuScreen>(*display, "Back");
    menu->addMenuItem(std::make_shared<MenuItemSingleLine>("Parent", []() {}));
    root.pushScreen(menu, true);
    root.loop(RemoteCommand::NONE);
    CHECK_FALSE(menu->needsRerender());
    REQUIRE(display->setStereoEnabled(true));
    display->drawForEachEye([&](ScreenSide) { display->fillScreen(display->bg); });
    root.showTemporaryMessage(
        "No history saved", []() {}, 0);
    auto message = root.getCurrentScreen();
    CHECK(std::equal(display->buffer().get(),
                     display->buffer().get() + CONFIG_DISPLAY_WIDTH * CONFIG_DISPLAY_HEIGHT,
                     display->rightBuffer().get()));
    message->back();
    CHECK(root.getCurrentScreen() == menu);
    CHECK_FALSE(menu->needsRerender());
    for (bool clear : {false, true}) {
        auto child = std::make_shared<GenericSettingsMenuScreen>(*display, "Child");
        child->addMenuItem(std::make_shared<MenuItemSingleLine>("Child", []() {}));
        root.pushScreen(child, true);
        root.loop(RemoteCommand::NONE);
        auto childPixels = std::vector<uint8_t>(display->buffer().get(),
                                                display->buffer().get() +
                                                    CONFIG_DISPLAY_WIDTH * CONFIG_DISPLAY_HEIGHT);
        root.popScreen(clear, true);
        CHECK(root.getCurrentScreen() == menu);
        CHECK_FALSE(std::equal(childPixels.begin(), childPixels.end(), display->buffer().get()));
    }
}

TEST_CASE("Saved depth errors remain above initial startup screens", "[stereo]") {
    auto display = createDisplay();
    PreferencesStore prefs;
    REQUIRE(prefs.begin(""));
    prefs.stereoDisparity.set(DisplaySystem::MAX_STEREO_DISPARITY + 1);
    prefs.dontShowWelcome.set(true);
    char directory[] = "/tmp/sol-startup-depth-XXXXXX";
    REQUIRE(mkdtemp(directory) != nullptr);
    defer { std::filesystem::remove_all(directory); };
    PosixFileSystem fileSystem(directory);
    LightingController lighting(prefs);
    Battery battery(fileSystem, prefs, telemetry);
    auto drm = std::make_shared<SolDrm>(prefs);
    LocalStore store(fileSystem, prefs, battery, telemetry, drm);
    RootUI root(*display, prefs, powerManager, telemetry, drm);
    root.setup(store, fileSystem, lighting);
    auto message = std::dynamic_pointer_cast<MsgPopup>(root.getCurrentScreen());
    REQUIRE(message != nullptr);
    std::vector<uint8_t> messagePixels(display->buffer().get(),
                                       display->buffer().get() +
                                           CONFIG_DISPLAY_WIDTH * CONFIG_DISPLAY_HEIGHT);
    root.loop(RemoteCommand::ENTER);
    REQUIRE(root.getCurrentScreen() != message);
    CHECK_FALSE(std::equal(messagePixels.begin(), messagePixels.end(), display->buffer().get()));
}

TEST_CASE("Stereo depth selection applies and rerenders immediately", "[stereo]") {
    auto display = createDisplay();
    PreferencesStore prefs;
    REQUIRE(prefs.begin(""));
    auto menu = GenericSettingsMenuScreen::stereoDepthMenu(*display, prefs, "Advanced");
    menu->render(*display);
    menu->clearNeedsRerender();
    menu->setSelectedIndex(
        DisplaySystem::MAX_STEREO_DISPARITY / DisplaySystem::STEREO_DISPARITY_STEP + 1);
    menu->render(*display);
    menu->clearNeedsRerender();
    menu->processCommand(RemoteCommand::ENTER);
    CHECK(display->stereoDisparity() == 4);
    CHECK(menu->needsRerender());
    menu->render(*display);
    CHECK(prefs.stereoDisparity.get() == 4);
    prefs.stereoDisparity.remove();
    auto menuDepth = GenericSettingsMenuScreen::stereoDepthMenu(*display, prefs, "Advanced", true);
    menuDepth->setSelectedIndex(4);
    menuDepth->processCommand(RemoteCommand::ENTER);
    CHECK(prefs.menuDisparity.get() == 4);
    prefs.menuDisparity.remove();
}

TEST_CASE("Stereo depth persists in preferences", "[stereo]") {
    auto tempPath = (std::filesystem::temp_directory_path() / "stereo-prefs-XXXXXX").string();
    int fd = mkstemp(tempPath.data());
    REQUIRE(fd >= 0);
    REQUIRE(close(fd) == 0);
    defer { std::filesystem::remove(tempPath); };
    PreferencesStore prefs;
    REQUIRE(prefs.begin(tempPath.c_str()));
    prefs.stereoDisparity.set(-2);
    PreferencesStore reloaded;
    REQUIRE(reloaded.begin(tempPath.c_str()));
    CHECK(reloaded.stereoDisparity.get() == -2);
    reloaded.stereoDisparity.remove();
}
