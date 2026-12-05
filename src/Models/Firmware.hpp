#pragma once

#include <Spiram/String.hpp>
#include <string>

#include "Models/JsonSerializable.hpp"

class Firmware : public JsonSerializable {
public:
    Firmware() = default;
    ~Firmware() override = default;

    std::string version;
    std::string url;
    int fileSize{};
    std::string md5;
    std::string appSha256;
    std::string compileTime;
    SpiramString releaseNotes;

    auto fromJson(const JsonObject &j) -> bool override {
        if (!j.containsKey("version") || !j.containsKey("url") || !j.containsKey("file_size") ||
            (!j.containsKey("md5") && !j.containsKey("md5_hash"))) {
            return false;
        }
        version = j["version"].as<std::string>();
        url = j["url"].as<std::string>();
        fileSize = j["file_size"].as<int>();
        // /sync/all uses 'md5' and /firmware uses 'md5_hash'
        md5 = j["md5"] | j["md5_hash"].as<std::string>();
        appSha256 = j["app_sha256"] | std::string("");
        compileTime = j["compile_time"] | std::string("");
        releaseNotes = j["release_notes"] | std::string("");
        return true;
    }

    [[nodiscard]] auto isNewerThan(const std::string &runningVersion,
                                   const std::string &runningSha256,
                                   const std::string &runningCompileTime) const -> bool;
};

// NOLINTNEXTLINE(readability-identifier-naming) - ArduinoJson requires this name
auto convertToJson(const Firmware &src, JsonVariant dst) -> bool;
