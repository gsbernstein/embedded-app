#include "SemVer.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <vector>

namespace {

// Parse a single dotted version segment without throwing. Returns false for empty
// segments (e.g. "1..2", "1.", ".1") and values that overflow a signed int.
auto parseSegment(const std::string &segment) -> bool {
    if (segment.empty()) {
        return false;
    }
    int64_t value = 0;
    for (char c : segment) {
        value = value * 10 + (c - '0');
        if (value > static_cast<int64_t>(std::numeric_limits<int>::max())) {
            return false;
        }
    }
    return true;
}

// Split a validated "digits and periods only" string into its numeric segments.
// Returns false if any segment is empty or overflows, in which case `out` is cleared.
auto splitVersion(const std::string &version, std::vector<int> &out) -> bool {
    out.clear();
    size_t start = 0;
    while (true) {
        size_t end = version.find('.', start);
        if (end == std::string::npos) {
            end = version.size();
        }
        const auto segment = version.substr(start, end - start);
        if (!parseSegment(segment)) {
            out.clear();
            return false;
        }
        out.push_back(std::stoi(segment));
        start = end + 1;
        if (end == version.size()) {
            break;
        }
    }
    return true;
}

} // namespace

auto SemVerCompareVersions(const std::string &version1, const std::string &version2)
    -> SemVerComparison {
    // If either version is empty, it is considered invalid
    if (version1.empty() || version2.empty()) {
        return SemVerComparison::Invalid;
    }
    // If it has non numeric or period characters it's invalid
    if (version1.find_first_not_of("0123456789.") != std::string::npos ||
        version2.find_first_not_of("0123456789.") != std::string::npos) {
        return SemVerComparison::Invalid;
    }

    // Split the version strings into individual parts. Malformed versions (empty
    // segments such as "1..2", or values too large for an int) are reported as
    // invalid rather than crashing on a failed std::stoi conversion.
    std::vector<int> parts1, parts2;
    if (!splitVersion(version1, parts1) || !splitVersion(version2, parts2)) {
        return SemVerComparison::Invalid;
    }

    // Compare each part of the versions
    for (size_t i = 0; i < std::max(parts1.size(), parts2.size()); i++) {
        int v1 = (i < parts1.size()) ? parts1[i] : 0;
        int v2 = (i < parts2.size()) ? parts2[i] : 0;

        if (v1 < v2) {
            return SemVerComparison::LessThan;
        } else if (v1 > v2) {
            return SemVerComparison::GreaterThan;
        }
    }

    return SemVerComparison::EqualTo;
}

auto SemVerIsValid(const std::string &version) -> bool {
    // A well-formed version compares equal to itself; a malformed one is Invalid.
    return SemVerCompareVersions(version, version) != SemVerComparison::Invalid;
}