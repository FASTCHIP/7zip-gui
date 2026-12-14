#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <istream>

namespace contentcompare {
enum class Result { equal, different, error, cancelled };
inline constexpr std::size_t blockSize = 32768;

// Both streams must be positioned at the start of independent binary inputs.
// A false callback cancels; done counts bytes compared, not total disk I/O.
// The caller owns file identity checks before and after the operation.
template<class Continue>
Result compare(std::istream &left, std::istream &right,
               std::uint64_t leftSize, std::uint64_t rightSize, Continue proceed) {
    if (!proceed(0, leftSize)) return Result::cancelled;
    if (!left.good() || !right.good() || left.rdbuf() == right.rdbuf()) return Result::error;
    if (leftSize != rightSize) return Result::different;
    std::array<char, blockSize> a, b;
    std::uint64_t done = 0;
    while (done < leftSize) {
        const auto n = static_cast<std::streamsize>(
            std::min<std::uint64_t>(blockSize, leftSize - done));
        try {
            if (!left.read(a.data(), n) || !right.read(b.data(), n)) return Result::error;
        } catch (...) {
            // A streambuf may throw a non-ios exception if badbit is enabled.
            return Result::error;
        }
        const bool same = std::memcmp(a.data(), b.data(), static_cast<std::size_t>(n)) == 0;
        done += static_cast<std::uint64_t>(n);
        if (!proceed(done, leftSize)) return Result::cancelled;
        if (!same) return Result::different;
    }
    // Reject growth even if both files acquired an identical suffix. At EOF,
    // peek can throw for a valid stream whose exception mask includes eofbit.
    for (auto *input : {&left, &right}) {
        try {
            if (input->peek() != std::char_traits<char>::eof()) return Result::error;
        } catch (const std::ios_base::failure &) {
            if (!input->eof() || input->fail()) return Result::error;
        } catch (...) {
            return Result::error;
        }
        if (!input->eof() || input->fail()) return Result::error;
    }
    return Result::equal;
}
} // namespace contentcompare
