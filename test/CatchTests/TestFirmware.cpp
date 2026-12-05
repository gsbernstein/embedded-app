#include <ArduinoJson.h>
#include <catch_amalgamated.hpp>

#include "Communications/SindarinAPI.hpp"
#include "Models/Firmware.hpp"
#include "Models/FirmwareResponse.hpp"

TEST_CASE("FirmwareResponse parses published latest.json manifest", "[firmware]") {
    const char *manifestJson = R"({
        "latest_glasses_firmware": {
            "version": "1.6.1",
            "url": "https://gsbernstein.github.io/embedded-app/firmware/v1.6.1/embedded-app.bin",
            "file_size": 2457600,
            "md5_hash": "0123456789abcdef0123456789abcdef",
            "release_notes": "Add auto-update support"
        }
    })";

    SpiRamJsonDocument doc(2048);
    auto err = deserializeJson(doc, manifestJson);
    REQUIRE(err == DeserializationError::Ok);

    FirmwareResponse resp;
    REQUIRE(resp.fromJson(doc.as<JsonObject>()));
    REQUIRE(resp.latestGlassesFirmware.version == "1.6.1");
    REQUIRE(resp.latestGlassesFirmware.url ==
            "https://gsbernstein.github.io/embedded-app/firmware/v1.6.1/embedded-app.bin");
    REQUIRE(resp.latestGlassesFirmware.fileSize == 2457600);
    REQUIRE(resp.latestGlassesFirmware.md5 == "0123456789abcdef0123456789abcdef");
    REQUIRE(resp.latestGlassesFirmware.releaseNotes == "Add auto-update support");
}

TEST_CASE("Firmware convertToJson preserves url", "[firmware]") {
    Firmware fw;
    fw.version = "1.6.1";
    fw.url = "https://gsbernstein.github.io/embedded-app/firmware/v1.6.1/embedded-app.bin";
    fw.fileSize = 2457600;
    fw.md5 = "0123456789abcdef0123456789abcdef";
    fw.releaseNotes = "Bug fixes";

    SpiRamJsonDocument doc(2048);
    JsonVariant dst = doc.to<JsonVariant>();
    REQUIRE(convertToJson(fw, dst));
    REQUIRE(dst["version"].as<std::string>() == "1.6.1");
    REQUIRE(dst["url"].as<std::string>() == fw.url);
    REQUIRE(dst["file_size"].as<int>() == 2457600);
    REQUIRE(dst["md5_hash"].as<std::string>() == "0123456789abcdef0123456789abcdef");
    REQUIRE(dst["release_notes"].as<std::string>() == "Bug fixes");

    Firmware roundTrip;
    REQUIRE(roundTrip.fromJson(doc.as<JsonObject>()));
    REQUIRE(roundTrip.version == fw.version);
    REQUIRE(roundTrip.url == fw.url);
    REQUIRE(roundTrip.fileSize == fw.fileSize);
    REQUIRE(roundTrip.md5 == fw.md5);
    REQUIRE(roundTrip.releaseNotes == fw.releaseNotes);
}

TEST_CASE("SindarinAPI firmware URL configuration and auth boundary", "[firmware]") {
    SindarinAPI api("https://api.sindarin.com");

    REQUIRE(api.getFirmwareUrl() == CONFIG_FIRMWARE_UPDATE_URL);
    REQUIRE_FALSE(api.isSindarinUrl(api.getFirmwareUrl().c_str()));
    REQUIRE(api.isSindarinUrl("https://api.sindarin.com/firmware/"));

    api.overrideFirmwareUrl("https://example.com/custom/latest.json");
    REQUIRE(api.getFirmwareUrl() == "https://example.com/custom/latest.json");
    REQUIRE_FALSE(api.isSindarinUrl(api.getFirmwareUrl().c_str()));

    api.overrideFirmwareUrl("");
    REQUIRE(api.getFirmwareUrl() == "https://api.sindarin.com/firmware/");
    REQUIRE(api.isSindarinUrl(api.getFirmwareUrl().c_str()));
}
