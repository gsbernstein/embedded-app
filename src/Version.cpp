#include "Version.hpp"

#include <StringUtil/StringUtil.hpp>
#include <cassert>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <esp_app_desc.h>

char versionString[16] = "\0";

auto GitVersionString() -> const char * { return esp_app_get_description()->version; }

auto ExtractVersion(const std::string &input) -> std::string {
    std::size_t start = input.find("release/v") + 9; // 9 is length of "release/v"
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

auto ParseCompileTimeIso(const char *dateStr, const char *timeStr) -> std::string {
    if (dateStr == nullptr || timeStr == nullptr) {
        return "";
    }

    int year = 0;
    int month = 0;
    int day = 0;

    // Support ISO "YYYY-MM-DD" (used in Simulator stub) and C __DATE__ "Mmm dd YYYY"
    if (std::sscanf(dateStr, "%4d-%2d-%2d", &year, &month, &day) != 3) {
        char monthStr[4] = {};
        if (std::sscanf(dateStr, "%3s %d %d", monthStr, &day, &year) != 3) {
            return "";
        }
        static constexpr const char *MONTHS[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                                 "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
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
        return "";
    }

    if (year < 2000 || month < 1 || month > 12 || day < 1 || day > 31 || hour < 0 || hour > 23 ||
        minute < 0 || minute > 59 || second < 0 || second > 59) {
        return "";
    }

    return StringFormat("%04d-%02d-%02dT%02d:%02d:%02d", year, month, day, hour, minute, second);
}

auto AppCompileTimeString() -> std::string {
    const esp_app_desc_t *desc = esp_app_get_description();
    if (desc == nullptr) {
        return "";
    }
    return ParseCompileTimeIso(desc->date, desc->time);
}
