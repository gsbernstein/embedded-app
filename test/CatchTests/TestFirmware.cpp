#include <ArduinoJson.h>
#include <Defer/Defer.hpp>
#include <catch_amalgamated.hpp>
#include <cstdint>
#include <cstdlib>
#include <ctime>

#include "Communications/SindarinAPI.hpp"
#include "Misc/SemVer.hpp"
#include "Models/Firmware.hpp"
#include "Models/FirmwareResponse.hpp"
#include "Version.hpp"

TEST_CASE("Version parses compile timestamps and formats app sha256", "[firmware]") {
    REQUIRE(ParseCompileTimeIso("Dec  5 2026", "00:54:26") == "2026-12-05T00:54:26");
    REQUIRE(ParseCompileTimeIso("Jan 12 2026", "23:59:59") == "2026-01-12T23:59:59");
    REQUIRE(ParseCompileTimeIso("2023-08-31", "12:34:56") == "2023-08-31T12:34:56");
    REQUIRE(ParseCompileTimeIso("Foo  5 2026", "12:00:00").empty());
    REQUIRE(ParseCompileTimeIso("Dec  5 2026", "invalid").empty());
    REQUIRE(ParseCompileTimeIso(nullptr, "12:00:00").empty());

    uint8_t sha[32] = {};
    for (int i = 0; i < 32; i++) {
        sha[i] = static_cast<uint8_t>(i);
    }
    std::string hex = FormatAppSha256(sha);
    REQUIRE(hex.size() == 64);
    REQUIRE(hex == "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
}

TEST_CASE("Version formats UTC compile timestamps in local timezone", "[firmware]") {
    const char *prevTz = std::getenv("TZ");
    std::string savedTz = prevTz != nullptr ? prevTz : "";
    bool hadTz = prevTz != nullptr;
    defer {
        if (hadTz) {
            setenv("TZ", savedTz.c_str(), 1);
        } else {
            unsetenv("TZ");
        }
        tzset();
    };

    setenv("TZ", "PST8PDT,M3.2.0,M11.1.0", 1);
    tzset();

    REQUIRE(FormatCompileTimeLocal("Dec  5 2026", "21:18:33") == "Dec 5, 2026 1:18 PM");
    REQUIRE(FormatCompileTimeLocal("Jul  4 2026", "21:18:33") == "Jul 4, 2026 2:18 PM");
    REQUIRE(FormatCompileTimeLocal("Dec  5 2026", "08:05:00") == "Dec 5, 2026 12:05 AM");
    REQUIRE(FormatCompileTimeLocal("Dec  5 2026", "20:00:00") == "Dec 5, 2026 12:00 PM");
    REQUIRE(FormatCompileTimeLocal("invalid", "21:18:33").empty());
}

TEST_CASE("FirmwareResponse parses published latest.json manifest and round-trips", "[firmware]") {
    const char *manifestJson = R"({
        "latest_glasses_firmware": {
            "version": "release/v1.6.0-2-gabcdef12",
            "app_sha256": "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
            "compile_time": "2026-12-05T00:54:26",
            "url": "https://gsbernstein.github.io/embedded-app/firmware/latest.bin",
            "file_size": 2457600,
            "md5_hash": "0123456789abcdef0123456789abcdef",
            "release_notes": "Auto-update build"
        }
    })";

    SpiRamJsonDocument doc(2048);
    auto err = deserializeJson(doc, manifestJson);
    REQUIRE(err == DeserializationError::Ok);

    FirmwareResponse resp;
    REQUIRE(resp.fromJson(doc.as<JsonObject>()));
    REQUIRE(resp.latestGlassesFirmware.version == "release/v1.6.0-2-gabcdef12");
    REQUIRE(resp.latestGlassesFirmware.appSha256 ==
            "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
    REQUIRE(resp.latestGlassesFirmware.compileTime == "2026-12-05T00:54:26");
    REQUIRE(resp.latestGlassesFirmware.url ==
            "https://gsbernstein.github.io/embedded-app/firmware/latest.bin");
    REQUIRE(resp.latestGlassesFirmware.fileSize == 2457600);
    REQUIRE(resp.latestGlassesFirmware.md5 == "0123456789abcdef0123456789abcdef");
    REQUIRE(resp.latestGlassesFirmware.releaseNotes == "Auto-update build");

    SpiRamJsonDocument outDoc(2048);
    JsonVariant dst = outDoc.to<JsonVariant>();
    REQUIRE(convertToJson(resp.latestGlassesFirmware, dst));
    REQUIRE(dst["url"].as<std::string>() == resp.latestGlassesFirmware.url);
    REQUIRE(dst["app_sha256"].as<std::string>() == resp.latestGlassesFirmware.appSha256);
    REQUIRE(dst["compile_time"].as<std::string>() == resp.latestGlassesFirmware.compileTime);

    Firmware roundTrip;
    REQUIRE(roundTrip.fromJson(outDoc.as<JsonObject>()));
    REQUIRE(roundTrip.appSha256 == resp.latestGlassesFirmware.appSha256);
    REQUIRE(roundTrip.compileTime == resp.latestGlassesFirmware.compileTime);
}

TEST_CASE("Firmware isNewerThan compares hash and compileTime with SemVer fallback", "[firmware]") {
    const std::string shaA(64, 'a');
    const std::string shaB(64, 'b');

    Firmware fw;
    fw.version = "1.6.0";
    fw.appSha256 = shaB;
    fw.compileTime = "2026-12-05T12:00:00";

    // Different hash + newer compile time -> update
    REQUIRE(fw.isNewerThan("1.6.0", shaA, "2026-12-05T11:59:59"));

    // Same hash + newer compile time -> already running this exact build
    REQUIRE_FALSE(fw.isNewerThan("1.6.0", shaB, "2026-12-05T11:59:59"));

    // Different hash + older compile time (e.g. local USB flash is newer) -> do not revert
    REQUIRE_FALSE(fw.isNewerThan("1.6.0", shaA, "2026-12-05T12:00:01"));

    // Different hash + equal compile time -> do not update
    REQUIRE_FALSE(fw.isNewerThan("1.6.0", shaA, "2026-12-05T12:00:00"));

    // Legacy manifest without appSha256 / compileTime falls back to SemVer
    Firmware legacy;
    legacy.version = "1.6.1";
    REQUIRE(legacy.isNewerThan("1.6.0", shaA, "2026-12-05T12:00:00"));
    REQUIRE_FALSE(legacy.isNewerThan("1.6.1", shaA, "2026-12-05T12:00:00"));

    // An unparseable running version is older than any valid upstream version
    REQUIRE(fw.isNewerThan("v1.6.0-unparseable", shaA, ""));
    REQUIRE(fw.isNewerThan("", shaA, ""));

    // An unparseable upstream version is never treated as an update
    Firmware badUpstream;
    badUpstream.version = "1.6.0..";
    REQUIRE_FALSE(badUpstream.isNewerThan("1.5.0", shaA, ""));
    REQUIRE_FALSE(badUpstream.isNewerThan("v1.6.0-unparseable", shaA, ""));
}

TEST_CASE("SindarinAPI firmware URL strategy", "[firmware]") {
    SindarinAPI api("https://api.sindarin.com");

    REQUIRE(api.getFirmwareUrl() == "https://gsbernstein.github.io/embedded-app/firmware/latest.json");

    api.setUseCustomFirmwareUpdate(false);
    REQUIRE(api.getFirmwareUrl() == "https://api.sindarin.com/firmware/");

    api.setUseCustomFirmwareUpdate(true);
    REQUIRE(api.getFirmwareUrl() == "https://gsbernstein.github.io/embedded-app/firmware/latest.json");
}
