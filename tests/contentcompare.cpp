#include "../src/contentcompare.h"
#include <algorithm>
#include <iostream>
#include <random>
#include <sstream>
#include <stdexcept>
#include <streambuf>
#include <string>
#include <vector>
using namespace contentcompare;
using Size = std::uint64_t;
struct Broken : std::streambuf {
    int_type underflow() override { throw std::runtime_error("read failure"); }
};
// Counts exactly how many bytes the algorithm pulls out of the stream, so a
// test can prove that nothing is read beyond the point where it stopped.
struct CountingBuf : std::streambuf {
    explicit CountingBuf(const std::string &s) : storage(s) {
        char *base = storage.empty() ? nullptr : &storage[0];
        setg(base, base, base + storage.size());
    }
    std::streamsize xsgetn(char *dst, std::streamsize n) override {
        const auto got = std::streambuf::xsgetn(dst, n);
        consumed += static_cast<std::uint64_t>(got);
        return got;
    }
    std::uint64_t consumed = 0;
private:
    std::string storage;
};
// Independent oracle: plain element-by-element comparison of std::string.
static bool refEqual(const std::string &a, const std::string &b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) if (a[i] != b[i]) return false;
    return true;
}
static std::string makeData(Size n, std::uint32_t seed) {
    std::mt19937 gen(seed);
    std::string s(static_cast<std::size_t>(n), '\0');
    for (auto &c : s) c = static_cast<char>(gen() & 0xffu);
    return s;
}
int main() {
    int checks = 0;
    auto check = [&](bool ok, int line) {
        ++checks;
        if (!ok) throw std::runtime_error("failed at line " + std::to_string(line));
    };
#define CHECK(x) check((x), __LINE__)
    auto go = [](Size,Size){ return true; };
    auto run = [&](const std::string &a,const std::string &b,Size n) {
        std::istringstream x(a), y(b);
        return compare(x,y,n,n,go);
    };
    CHECK(run("","",0)==Result::equal);
    CHECK(run("a","b",1)==Result::different);
    CHECK(run("abc","ab",3)==Result::error);
    CHECK(run("ab","ab",3)==Result::error);
    CHECK(run("abc","abc",2)==Result::error);
    CHECK(run("","x",0)==Result::error);
    CHECK(run("x","",0)==Result::error);
    CHECK(run("","",Size{1}<<34)==Result::error);
    for (auto n : {blockSize-1,blockSize,blockSize+1,blockSize*3+13}) {
        std::string a(n,'\0'), b(a);
        CHECK(run(a,b,n)==Result::equal);
        b.back()='\xff';
        CHECK(run(a,b,n)==Result::different);
    }
    std::string data(blockSize*2+1,'z');
    std::istringstream x(data), y(data);
    CHECK(compare(x,y,1,2,go)==Result::different);
    CHECK(compare(x,x,0,0,go)==Result::error);
    CHECK(compare(x,y,data.size(),data.size(),[](Size,Size){return false;})==Result::cancelled);
    CHECK(x.tellg()==0 && y.tellg()==0);
    std::vector<Size> seen;
    auto cancel = [&](Size done,Size total){
        CHECK(total==data.size()); seen.push_back(done); return done<blockSize;
    };
    CHECK(compare(x,y,data.size(),data.size(),cancel)==Result::cancelled);
    CHECK(seen==std::vector<Size>({0,blockSize}));
    CHECK(x.tellg()==std::streampos(blockSize) && y.tellg()==x.tellg());
    std::istringstream l(data),r(data);
    seen.clear();
    CHECK(compare(l,r,data.size(),data.size(),[&](Size done,Size){seen.push_back(done);return true;})==Result::equal);
    CHECK(seen==std::vector<Size>({0,blockSize,2*blockSize,data.size()}));
    std::istringstream p("1"),q("1");
    p.exceptions(std::ios::badbit|std::ios::failbit|std::ios::eofbit);
    CHECK(compare(p,q,1,1,go)==Result::equal);
    for (int n : {0,1}) for (bool throws : {false,true}) {
        Broken broken;
        std::istream bad(&broken);
        if (throws) bad.exceptions(std::ios::badbit);
        std::istringstream normal(n?"1":"");
        CHECK(compare(normal,bad,n,n,go)==Result::error);
    }

    // ---- second pass: independent oracle over synthetic data ----
    // Bytes consumed must be exactly the block containing the first mismatch,
    // and the progress callback must be monotone and end at that block.
    auto checkPair = [&](const std::string &a, const std::string &b) {
        CountingBuf ba(a), bb(b);
        std::istream ax(&ba), bx(&bb);
        const auto na = static_cast<Size>(a.size());
        const auto nb = static_cast<Size>(b.size());
        std::vector<Size> progress;
        const auto res = compare(ax, bx, na, nb, [&](Size done, Size total) {
            CHECK(total == na);
            CHECK(done <= total);
            CHECK(ba.consumed == done && bb.consumed == done);
            if (!progress.empty()) CHECK(done >= progress.back());
            progress.push_back(done);
            return true;
        });
        const bool same = refEqual(a, b);
        CHECK(res == (same ? Result::equal : Result::different));
        CHECK(!progress.empty() && progress.front() == 0);
        Size expected = na;
        if (!same) {
            if (na != nb) {
                expected = 0; // size mismatch is decided before any read
            } else {
                std::size_t firstDiff = 0;
                while (a[firstDiff] == b[firstDiff]) ++firstDiff;
                expected = std::min<Size>(na, (static_cast<Size>(firstDiff) / blockSize + 1) * blockSize);
            }
        }
        CHECK(progress.back() == expected);
        CHECK(ba.consumed == expected && bb.consumed == expected);
    };
    const std::vector<Size> sizes = {0, 1, 2, blockSize - 1, blockSize,
                                     blockSize + 1, 2 * blockSize,
                                     2 * blockSize + 7, 3 * blockSize + 1};
    for (std::uint32_t k = 0; k < sizes.size(); ++k) {
        const Size n = sizes[k];
        std::string base = makeData(n, 1000 + k);
        checkPair(base, base);
        if (n == 0) continue;
        for (Size pos : {Size{0}, n - 1, blockSize - 1, blockSize, blockSize + 1, n / 2}) {
            if (pos >= n) continue;
            std::string mutated = base;
            mutated[static_cast<std::size_t>(pos)] ^= static_cast<char>(0x5a);
            checkPair(base, mutated);
            checkPair(mutated, base);
        }
        std::string longer = base + "x", shorter = base.substr(0, n - 1);
        checkPair(base, longer);   // growth
        checkPair(longer, base);
        checkPair(base, shorter);  // truncation
        checkPair(shorter, base);
    }
    // Deterministic pseudo-random cross-check with the oracle on small inputs.
    std::mt19937 rng(0x5eed1234u);
    for (int iter = 0; iter < 200; ++iter) {
        const Size n = static_cast<Size>(rng() % 300);
        std::string base = makeData(n, 50000u + static_cast<std::uint32_t>(iter));
        std::string other = base;
        if (n && (rng() & 1u)) other[static_cast<std::size_t>(rng() % n)] ^= static_cast<char>(1u << (rng() % 8));
        checkPair(base, other);
    }
    // Single byte substitution in a block that is not the first one.
    {
        std::string a = makeData(blockSize * 2 + 11, 7), b = a;
        b[static_cast<std::size_t>(blockSize + 3)] ^= 0x01;
        checkPair(a, b);
    }
    // Cancellation after several blocks: no byte may be read past the stop point,
    // and the result must be cancelled rather than different.
    {
        std::string a = makeData(blockSize * 4 + 5, 11), b = a;
        b[static_cast<std::size_t>(blockSize * 3 + 2)] ^= 0xff; // diff after cancel point
        CountingBuf ba(a), bb(b);
        std::istream ax(&ba), bx(&bb);
        const auto n = static_cast<Size>(a.size());
        std::vector<Size> progress;
        Size stoppedAt = 0;
        const auto res = compare(ax, bx, n, n, [&](Size done, Size total) {
            CHECK(total == n);
            CHECK(ba.consumed == done && bb.consumed == done);
            progress.push_back(done);
            if (done == 3 * blockSize) { stoppedAt = done; return false; }
            return true;
        });
        CHECK(res == Result::cancelled);
        CHECK(progress == std::vector<Size>({0, blockSize, 2 * blockSize, 3 * blockSize}));
        CHECK(stoppedAt == 3 * blockSize);
        CHECK(ba.consumed == stoppedAt && bb.consumed == stoppedAt);
    }
    // Cancel at the final boundary: every byte compared, still cancelled.
    {
        std::string a = makeData(blockSize + 3, 13);
        CountingBuf ba(a), bb(a);
        std::istream ax(&ba), bx(&bb);
        const auto n = static_cast<Size>(a.size());
        Size last = 0;
        const auto res = compare(ax, bx, n, n, [&](Size done, Size total) {
            CHECK(total == n);
            CHECK(ba.consumed == done && bb.consumed == done);
            last = done;
            return done < total;
        });
        CHECK(res == Result::cancelled);
        CHECK(last == n);
        CHECK(ba.consumed == n && bb.consumed == n);
    }
    // Size mismatch is reported before any read.
    {
        std::string a = makeData(blockSize + 1, 17);
        CountingBuf ba(a), bb(a);
        std::istream ax(&ba), bx(&bb);
        CHECK(compare(ax, bx, blockSize + 1, blockSize, go) == Result::different);
        CHECK(ba.consumed == 0 && bb.consumed == 0);
    }
    // Declared size disagreeing with the actual stream is an error, not a verdict.
    for (int delta : {-1, 1}) {
        std::string a = makeData(blockSize + 1, 29);
        CountingBuf ba(a), bb(a);
        std::istream ax(&ba), bx(&bb);
        const auto declared = static_cast<Size>(static_cast<long long>(a.size()) + delta);
        CHECK(compare(ax, bx, declared, declared, go) == Result::error);
    }
    std::cout << "CONTENT PASS: " << checks << " checks\n";
}