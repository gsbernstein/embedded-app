#include "Version.hpp"

#include <StringUtil/StringUtil.hpp>
#include <cassert>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <esp_app_desc.h>

char versionString[16] = "\0";

auto GitVersionString() -> const char * { return esp_app_get_description()->version; }

auto ExtractVersion(const std::string &input) -> std::string {
    const auto found = input.find("release/v");
    if (found == std::string::npos) {
        // Without the "release/v" prefix there is nothing to strip; treat the whole
        // string as the version. (Blindly adding 9 to npos would wrap to 8 and make
        // substr() throw std::out_of_range for short inputs.)
        return input;
    }
    std::size_t start = found + 9; // 9 is length of "release/v"
    std::size_t end = input.find('-', start);

    // If no dash is found, use the end of the string
    if (end == std::string::npos) {
        end = input.length();
    }
    return input.substr(start, end - start);
}

auto SemanticVersionString() -> const char * {
    if (versionString[0] == '\0') {
        auto gitVersion = GitVersionString();
        ExtractVersion(gitVersion).copy(versionString, 15);
    }
    return versionString;
}

auto FormatReaderFirmwareString(const std::string &gitVersion) -> std::string {
    // An exact release-tag build's describe output is exactly "release/v" plus the
    // semantic version; anything else is a custom build
    const auto semver = ExtractVersion(gitVersion);
    if (!semver.empty() && gitVersion == "release/v" + semver) {
        return semver;
    }
    if (gitVersion.empty()) {
        return "custom";
    }
    // Identify custom builds by their git hash. `git describe` appends "-g<hash>"
    // for post-tag builds and falls back to the bare hash when no tag is
    // reachable; keep just the hash so narrow displays don't truncate it away.
    const auto hashPos = gitVersion.rfind("-g");
    if (hashPos != std::string::npos && hashPos + 2 < gitVersion.size()) {
        return "custom (" + gitVersion.substr(hashPos + 2) + ")";
    }
    return "custom (" + gitVersion + ")";
}

auto FormatAppSha256(const uint8_t sha256[32]) -> std::string {
    if (sha256 == nullptr) {
        return "";
    }
    static constexpr char HEX_DIGITS[] = "0123456789abcdef";
    std::string result(64, '0');
    for (size_t i = 0; i < 32; i++) {
        result[i * 2] = HEX_DIGITS[(sha256[i] >> 4) & 0x0F];
        result[i * 2 + 1] = HEX_DIGITS[sha256[i] & 0x0F];
    }
    return result;
}

auto AppElfSha256String() -> std::string {
    const esp_app_desc_t *desc = esp_app_get_description();
    if (desc == nullptr) {
        return "";
    }
    return FormatAppSha256(desc->app_elf_sha256);
}

namespace {

constexpr const char *MONTHS[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                  "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

struct ParsedCompileTime {
    int year{};
    int month{};
    int day{};
    int hour{};
    int minute{};
    int second{};
};

auto ParseCompileTimeComponents(const char *dateStr, const char *timeStr, ParsedCompileTime &out)
    -> bool {
    if (dateStr == nullptr || timeStr == nullptr) {
        return false;
    }

    int year = 0;
    int month = 0;
    int day = 0;

    // Support ISO "YYYY-MM-DD" (used in Simulator stub) and C __DATE__ "Mmm dd YYYY"
    if (std::sscanf(dateStr, "%4d-%2d-%2d", &year, &month, &day) != 3) {
        char monthStr[4] = {};
        if (std::sscanf(dateStr, "%3s %d %d", monthStr, &day, &year) != 3) {
            return false;
        }
        month = 0;
        for (int i = 0; i < 12; i++) {
            if (std::strncmp(monthStr, MONTHS[i], 3) == 0) {
                month = i + 1;
                break;
            }
        }
    }

    int hour = 0;
    int minute = 0;
    int second = 0;
    if (std::sscanf(timeStr, "%2d:%2d:%2d", &hour, &minute, &second) != 3) {
        return false;
    }

    if (year < 2000 || month < 1 || month > 12 || day < 1 || day > 31 || hour < 0 || hour > 23 ||
        minute < 0 || minute > 59 || second < 0 || second > 59) {
        return false;
    }

    out = {year, month, day, hour, minute, second};
    return true;
}

// Howard Hinnant's civil-from-days inverse (days since 1970-01-01):
// https://howardhinnant.github.io/date_algorithms.html#days_from_civil
auto DaysFromCivil(int64_t year, unsigned month, unsigned day) -> int64_t {
    year -= month <= 2 ? 1 : 0;
    const int64_t era = (year >= 0 ? year : year - 399) / 400;
    const auto yoe = static_cast<unsigned>(year - era * 400);
    const unsigned doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

} // namespace

auto ParseCompileTimeIso(const char *dateStr, const char *timeStr) -> std::string {
    ParsedCompileTime parsed;
    if (!ParseCompileTimeComponents(dateStr, timeStr, parsed)) {
        return "";
    }
    return StringFormat("%04d-%02d-%02dT%02d:%02d:%02d", parsed.year, parsed.month, parsed.day,
                        parsed.hour, parsed.minute, parsed.second);
}

auto AppCompileTimeString() -> std::string {
    const esp_app_desc_t *desc = esp_app_get_description();
    if (desc == nullptr) {
        return "";
    }
    return ParseCompileTimeIso(desc->date, desc->time);
}

auto FormatCompileTimeLocal(const char *dateStr, const char *timeStr) -> std::string {
    ParsedCompileTime parsed;
    if (!ParseCompileTimeComponents(dateStr, timeStr, parsed)) {
        return "";
    }

    int64_t days = DaysFromCivil(parsed.year, static_cast<unsigned>(parsed.month),
                                 static_cast<unsigned>(parsed.day));
    time_t epoch = static_cast<time_t>(days * 86400 + parsed.hour * 3600 + parsed.minute * 60 +
                                       parsed.second);
    struct tm localTm {};
    if (localtime_r(&epoch, &localTm) == nullptr) {
        return "";
    }

    if (localTm.tm_mon < 0 || localTm.tm_mon >= 12) {
        return "";
    }
    int hour12 = localTm.tm_hour % 12;
    if (hour12 == 0) {
        hour12 = 12;
    }
    const char *ampm = localTm.tm_hour >= 12 ? "PM" : "AM";
    return StringFormat("%s %d, %04d %d:%02d %s", MONTHS[localTm.tm_mon], localTm.tm_mday,
                        localTm.tm_year + 1900, hour12, localTm.tm_min, ampm);
}

auto AppCompileTimeLocalString() -> std::string {
    const esp_app_desc_t *desc = esp_app_get_description();
    if (desc == nullptr) {
        return "";
    }
    return FormatCompileTimeLocal(desc->date, desc->time);
}
