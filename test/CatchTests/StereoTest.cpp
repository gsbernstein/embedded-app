#include <algorithm>
#include <catch_amalgamated.hpp>

#include "DisplayUtil.hpp"

TEST_CASE("eyeShift splits disparity between the eyes", "[stereo]") {
    for (int disparity = -5; disparity <= 5; disparity++) {
        CAPTURE(disparity);
        CHECK(DisplaySystem::eyeShift(ScreenSide::Left, disparity) -
                  DisplaySystem::eyeShift(ScreenSide::Right, disparity) ==
              disparity);
        CHECK(DisplaySystem::eyeShift(ScreenSide::Both, disparity) == 0);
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
