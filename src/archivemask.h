#pragma once
#include <cstddef>

namespace archivemask {
// Input sequences contain Unicode scalar values, not UTF-16 code units.
// A slash anchors the pattern to the full path; stars never consume slashes.
template<class Sequence, class Equal>
bool matches(const Sequence &pattern, const Sequence &path, Equal equal) {
    const std::size_t n = pattern.size(), m = path.size();
    if (!n || !m) return false;
    std::size_t p = 0, t = 0, star = n, retry = 0;
    while (p < n && pattern[p] != U'/') ++p;
    if (p == n) {
        t = m;
        while (t && path[t-1] != U'/') --t;
    }
    p = 0;
    while (t < m) {
        if (p < n && pattern[p] == U'*') {
            star = p++;
            retry = t;
        } else if (path[t] == U'/') {
            if (p == n || pattern[p] != U'/') return false;
            ++p; ++t;
            star = n;
        } else if (p < n && (pattern[p] == U'?' || equal(pattern[p], path[t]))) {
            ++p; ++t;
        } else if (star != n) {
            p = star + 1;
            t = ++retry;
        } else return false;
    }
    while (p < n && pattern[p] == U'*') ++p;
    return p == n;
}
} // namespace archivemask
