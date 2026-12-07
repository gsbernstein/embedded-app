#include <catch_amalgamated.hpp>

#include "Misc/SemVer.hpp"

TEST_CASE("Test SemVer", "[semver]") {
    REQUIRE(SemVerCompareVersions("1.0.0", "1.0.0") == SemVerComparison::EqualTo);
    REQUIRE(SemVerCompareVersions("1.0.0", "1.0.1") == SemVerComparison::LessThan);
    REQUIRE(SemVerCompareVersions("1.0.1", "1.0.0") == SemVerComparison::GreaterThan);
    REQUIRE(SemVerCompareVersions("1.0.0", "1.1.0") == SemVerComparison::LessThan);
    REQUIRE(SemVerCompareVersions("1.1.0", "1.0.0") == SemVerComparison::GreaterThan);
    REQUIRE(SemVerCompareVersions("1.0.0", "2.0.0") == SemVerComparison::LessThan);
    REQUIRE(SemVerCompareVersions("2.0.0", "1.0.0") == SemVerComparison::GreaterThan);
    REQUIRE(SemVerCompareVersions("1.0.1", "1.0.0.99") == SemVerComparison::GreaterThan);
    REQUIRE(SemVerCompareVersions("1.0.0.99", "1.0.1") == SemVerComparison::LessThan);
    REQUIRE(SemVerCompareVersions("1.0.99", "1.1.0") == SemVerComparison::LessThan);
    REQUIRE(SemVerCompareVersions("1.1.0", "1.0.99") == SemVerComparison::GreaterThan);
    REQUIRE(SemVerCompareVersions("1.0.0", "") == SemVerComparison::Invalid);
    REQUIRE(SemVerCompareVersions("", "1.0.0") == SemVerComparison::Invalid);
    REQUIRE(SemVerCompareVersions("asdf", "1.0.0") == SemVerComparison::Invalid);
}

TEST_CASE("Test SemVer with complex version numbers", "[semver]") {
    REQUIRE(SemVerCompareVersions("1.5.0", "1.5.0.99") == SemVerComparison::LessThan);
    REQUIRE(SemVerCompareVersions("1.5.0.99", "1.5.0") == SemVerComparison::GreaterThan);
    REQUIRE(SemVerCompareVersions("1.5.0.99", "1.5.0.99.1") == SemVerComparison::LessThan);
    REQUIRE(SemVerCompareVersions("1.5.0.99.1", "1.5.0.99") == SemVerComparison::GreaterThan);
    REQUIRE(SemVerCompareVersions("1.5.0.99.1", "1.5.1") == SemVerComparison::LessThan);
    REQUIRE(SemVerCompareVersions("1.5.1", "1.5.0.99.1") == SemVerComparison::GreaterThan);
}

TEST_CASE("Test SemVer with v prefix", "[semver]") {
    REQUIRE(SemVerCompareVersions("v1.5.0", "v1.5.0.99") == SemVerComparison::Invalid);
    REQUIRE(SemVerCompareVersions("v1.5.0.99.1", "v1.5.1") == SemVerComparison::Invalid);
}

TEST_CASE("Test SemVer with malformed versions", "[semver]") {
    // Empty segments must be reported as Invalid, not crash on a failed stoi conversion
    REQUIRE(SemVerCompareVersions("1..2", "1.0.0") == SemVerComparison::Invalid);
    REQUIRE(SemVerCompareVersions("1.0.0", "1..2") == SemVerComparison::Invalid);
    REQUIRE(SemVerCompareVersions(".1.0", "1.0.0") == SemVerComparison::Invalid);
    REQUIRE(SemVerCompareVersions("1.0.0", ".1.0") == SemVerComparison::Invalid);
    REQUIRE(SemVerCompareVersions("1.0.", "1.0.0") == SemVerComparison::Invalid);
    REQUIRE(SemVerCompareVersions(".", "1.0.0") == SemVerComparison::Invalid);

    // Segments that overflow a signed int must be Invalid, not throw std::out_of_range
    REQUIRE(SemVerCompareVersions("99999999999999999999.0", "1.0.0") == SemVerComparison::Invalid);
    REQUIRE(SemVerCompareVersions("1.0.0", "99999999999999999999.0") == SemVerComparison::Invalid);

    // Well-formed versions with leading zeros still parse and compare correctly
    REQUIRE(SemVerCompareVersions("01.02", "1.2") == SemVerComparison::EqualTo);
    REQUIRE(SemVerCompareVersions("1.02", "1.3") == SemVerComparison::LessThan);
}

TEST_CASE("Test SemVerIsValid", "[semver]") {
    REQUIRE(SemVerIsValid("1.0.0"));
    REQUIRE(SemVerIsValid("0.2.99"));
    REQUIRE(SemVerIsValid("01.02"));
    REQUIRE_FALSE(SemVerIsValid(""));
    REQUIRE_FALSE(SemVerIsValid("1..2"));
    REQUIRE_FALSE(SemVerIsValid(".1.0"));
    REQUIRE_FALSE(SemVerIsValid("1.0."));
    REQUIRE_FALSE(SemVerIsValid("99999999999999999999.0"));
    REQUIRE_FALSE(SemVerIsValid("v1.0"));
    REQUIRE_FALSE(SemVerIsValid("asdf"));
}
