#include <catch_amalgamated.hpp>

#include "Version.hpp"

TEST_CASE("Test Version", "[version]") {
    REQUIRE(ExtractVersion("release/v0.7.1") == "0.7.1");
    REQUIRE(ExtractVersion("release/v0.7.1-dirty") == "0.7.1");
    REQUIRE(ExtractVersion("release/v0.7.1-2-ad873cbd") == "0.7.1");
    REQUIRE(ExtractVersion("release/v0.7.1-2-ad873cbd-dir") == "0.7.1");
    // Inputs without the "release/v" marker must not crash or produce garbage
    REQUIRE(ExtractVersion("v1.0") == "v1.0");
    REQUIRE(ExtractVersion("0.7.1") == "0.7.1");
    REQUIRE(ExtractVersion("") == "");
    REQUIRE(ExtractVersion("release/v") == "");
}

TEST_CASE("Test FormatReaderFirmwareString", "[version]") {
    // An exact release-tag build shows just its semantic version
    REQUIRE(FormatReaderFirmwareString("release/v0.7.1") == "0.7.1");

    // Custom builds are identified by their git hash, kept short so narrow
    // displays don't truncate it away
    REQUIRE(FormatReaderFirmwareString("release/v0.7.1-9-g1348e563") == "custom (1348e563)");
    REQUIRE(FormatReaderFirmwareString("release/v0.7.0-10-g496e01e2-dir") ==
            "custom (496e01e2-dir)");
    REQUIRE(FormatReaderFirmwareString("f1819b80") == "custom (f1819b80)");
    REQUIRE(FormatReaderFirmwareString("release/v0.7.1-dirty") == "custom (release/v0.7.1-dirty)");
    REQUIRE(FormatReaderFirmwareString("") == "custom");
}
