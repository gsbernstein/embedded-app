#include <string>

enum class SemVerComparison { LessThan, EqualTo, GreaterThan, Invalid };

auto SemVerCompareVersions(const std::string &version1, const std::string &version2)
    -> SemVerComparison;

// True if the version string parses as a well-formed dotted numeric version.
auto SemVerIsValid(const std::string &version) -> bool;
