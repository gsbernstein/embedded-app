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
    // A malformed version is older than any valid one; two malformed versions are Invalid
    REQUIRE(SemVerCompareVersions("1.0.0", "") == SemVerComparison::GreaterThan);
    REQUIRE(SemVerCompareVersions("", "1.0.0") == SemVerComparison::LessThan);
    REQUIRE(SemVerCompareVersions("asdf", "1.0.0") == SemVerComparison::LessThan);
    REQUIRE(SemVerCompareVersions("asdf", "v1.0.0") == SemVerComparison::Invalid);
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
    // Malformed versions must be ordered below valid ones, not crash on a failed
    // stoi conversion. Empty segments:
    REQUIRE(SemVerCompareVersions("1..2", "1.0.0") == SemVerComparison::LessThan);
    REQUIRE(SemVerCompareVersions("1.0.0", "1..2") == SemVerComparison::GreaterThan);
    REQUIRE(SemVerCompareVersions(".1.0", "1.0.0") == SemVerComparison::LessThan);
    REQUIRE(SemVerCompareVersions("1.0.0", ".1.0") == SemVerComparison::GreaterThan);
    REQUIRE(SemVerCompareVersions("1.0.", "1.0.0") == SemVerComparison::LessThan);
    REQUIRE(SemVerCompareVersions(".", "1.0.0") == SemVerComparison::LessThan);

    // Segments that overflow a signed int:
    REQUIRE(SemVerCompareVersions("99999999999999999999.0", "1.0.0") == SemVerComparison::LessThan);
    REQUIRE(SemVerCompareVersions("1.0.0", "99999999999999999999.0") ==
            SemVerComparison::GreaterThan);

    // Two malformed versions cannot be ordered against each other
    REQUIRE(SemVerCompareVersions("1..2", "asdf") == SemVerComparison::Invalid);
    REQUIRE(SemVerCompareVersions("", "") == SemVerComparison::Invalid);

    // Well-formed versions with leading zeros still parse and compare correctly
    REQUIRE(SemVerCompareVersions("01.02", "1.2") == SemVerComparison::EqualTo);
    REQUIRE(SemVerCompareVersions("1.02", "1.3") == SemVerComparison::LessThan);
}
