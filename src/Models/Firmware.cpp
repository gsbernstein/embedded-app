#include "Firmware.hpp"

#include "Misc/SemVer.hpp"

auto Firmware::isNewerThan(const std::string &runningVersion, const std::string &runningSha256,
                           const std::string &runningCompileTime) const -> bool {
    if (!appSha256.empty() && !compileTime.empty() && !runningSha256.empty() &&
        !runningCompileTime.empty()) {
        return appSha256 != runningSha256 && compileTime > runningCompileTime;
    }
    auto comparison = SemVerCompareVersions(version, runningVersion);
    if (comparison == SemVerComparison::Invalid) {
        // Treat an unparseable running version as older than any valid upstream version,
        // but never treat an unparseable upstream version as an update.
        return SemVerIsValid(version);
    }
    return comparison == SemVerComparison::GreaterThan;
}

// NOLINTNEXTLINE(readability-identifier-naming) - ArduinoJson requires this name
auto convertToJson(const Firmware &src, JsonVariant dst) -> bool {
    dst["version"] = src.version;
    dst["url"] = src.url;
    dst["file_size"] = src.fileSize;
    dst["md5_hash"] = src.md5;
    if (!src.appSha256.empty()) {
        dst["app_sha256"] = src.appSha256;
    }
    if (!src.compileTime.empty()) {
        dst["compile_time"] = src.compileTime;
    }
    dst["release_notes"] = src.releaseNotes;

    return true;
}
