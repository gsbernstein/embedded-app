#include <array>
#include <catch_amalgamated.hpp>

#include "DisplayUtil.hpp"

extern int FakeEinkET013TT1ParticleMovement;

TEST_CASE("FakeEinkET013TT1 tracks per-eye transition history and fallbacks", "[stereo]") {
    const EinkET013TT1Waveform transitionWaveform = {
        "TEST_TRANSITION", 1, {{Frame{NOCHG, WHITE, BLACK, NOCHG}}}};
    constexpr size_t bufferBytes = CONFIG_DISPLAY_WIDTH * CONFIG_DISPLAY_HEIGHT / 8;
    constexpr int sampleIndex = 20 * CONFIG_DISPLAY_WIDTH + 10;

    std::array<uint8_t, bufferBytes> whiteBuf{};
    std::array<uint8_t, bufferBytes> blackBuf{};
    whiteBuf.fill(0xFF);
    blackBuf.fill(0x00);

    auto display = createDisplay();
    auto *driver = display->getDriver();
    REQUIRE(driver != nullptr);

    SECTION("Per-eye history stays isolated after single-eye updates") {
        driver->setSkipWaveform(true);
        driver->update(transitionWaveform, whiteBuf.data());
        driver->update(transitionWaveform, blackBuf.data(), INT32_MAX, BC_WAVEFORM_NONE,
                       ScreenSide::Right);
        CHECK(driver->buffer()[sampleIndex] == 255);
        CHECK(driver->rightBuffer()[sampleIndex] == 0);

        // Left transitions 1 -> 0 (BLACK), right transitions 0 -> 1 (WHITE)
        driver->setSkipWaveform(false);
        driver->update(transitionWaveform, blackBuf.data(), INT32_MAX, BC_WAVEFORM_NONE,
                       ScreenSide::Both, EinkBox::zero(), whiteBuf.data());
        CHECK(driver->buffer()[sampleIndex] == 255 - FakeEinkET013TT1ParticleMovement);
        CHECK(driver->rightBuffer()[sampleIndex] == FakeEinkET013TT1ParticleMovement);

        // Repeating the same buffers should trigger NOCHG (0 -> 0 and 1 -> 1)
        driver->update(transitionWaveform, blackBuf.data(), INT32_MAX, BC_WAVEFORM_NONE,
                       ScreenSide::Both, EinkBox::zero(), whiteBuf.data());
        CHECK(driver->buffer()[sampleIndex] == 255 - FakeEinkET013TT1ParticleMovement);
        CHECK(driver->rightBuffer()[sampleIndex] == FakeEinkET013TT1ParticleMovement);
    }

    SECTION("Null rightBuffer falls back to left buffer for both eyes") {
        driver->setSkipWaveform(true);
        driver->update(transitionWaveform, whiteBuf.data(), INT32_MAX, BC_WAVEFORM_NONE,
                       ScreenSide::Both, EinkBox::zero(), blackBuf.data());
        CHECK(driver->buffer()[sampleIndex] == 255);
        CHECK(driver->rightBuffer()[sampleIndex] == 0);

        driver->update(transitionWaveform, blackBuf.data(), INT32_MAX, BC_WAVEFORM_NONE,
                       ScreenSide::Both, EinkBox::zero(), nullptr);
        CHECK(driver->buffer()[sampleIndex] == 0);
        CHECK(driver->rightBuffer()[sampleIndex] == 0);

        driver->setSkipWaveform(false);
        driver->update(transitionWaveform, whiteBuf.data(), INT32_MAX, BC_WAVEFORM_NONE,
                       ScreenSide::Both, EinkBox::zero(), nullptr);
        CHECK(driver->buffer()[sampleIndex] == FakeEinkET013TT1ParticleMovement);
        CHECK(driver->rightBuffer()[sampleIndex] == FakeEinkET013TT1ParticleMovement);
    }

    SECTION("Switching from skipWaveform to simulated waveform uses updated history") {
        driver->setSkipWaveform(true);
        driver->update(transitionWaveform, blackBuf.data(), INT32_MAX, BC_WAVEFORM_NONE,
                       ScreenSide::Both, EinkBox::zero(), whiteBuf.data());
        driver->update(transitionWaveform, whiteBuf.data(), INT32_MAX, BC_WAVEFORM_NONE,
                       ScreenSide::Both, EinkBox::zero(), blackBuf.data());
        CHECK(driver->buffer()[sampleIndex] == 255);
        CHECK(driver->rightBuffer()[sampleIndex] == 0);

        driver->setSkipWaveform(false);
        driver->update(transitionWaveform, whiteBuf.data(), INT32_MAX, BC_WAVEFORM_NONE,
                       ScreenSide::Both, EinkBox::zero(), blackBuf.data());
        CHECK(driver->buffer()[sampleIndex] == 255);
        CHECK(driver->rightBuffer()[sampleIndex] == 0);
    }
}
