#include <string>

enum class SemVerComparison { LessThan, EqualTo, GreaterThan, Invalid };

// Compares dotted numeric version strings (e.g. "1.2.3"). A malformed version is
// ordered below any valid version; two malformed versions compare Invalid.
auto SemVerCompareVersions(const std::string &version1, const std::string &version2)
    -> SemVerComparison;