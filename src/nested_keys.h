#pragma once
// Per-level password selection for nested 7z/ZIP chains (chain of 1..3 members).
//
// Portable on purpose: no Qt, no I/O, no logging. The worker maps the returned
// codes onto its own error vocabulary and never puts a secret into a log, an
// argument list or a stored setting; keys only travel inside the request that
// the worker reads from its stdin.
//
// Level numbering: level 0 is the outer archive file itself, level i is the
// archive extracted from chain member i-1, and the last level is the innermost
// archive that the user actually edits. An empty key means "no secret for this
// level". Encryption of a level is always taken from the entry table of the
// archive that was opened, never from the encrypted flag of the member that
// contains it.
#include <cstddef>
#include <string>
#include <vector>

namespace nestedkeys {

enum class Code {
    ok,
    format,   // inconsistent request: both key forms, stray flag, wrong length
    password, // unusable key bytes, or an encrypted level without a key
    limit     // level count outside the supported range
};

struct Request {
    std::size_t levels = 0; // chain size + 1
    std::size_t maxLevels = 4; // deepest supported chain + 1 for edits
    bool hasPassword = false;
    std::string password;
    bool hasPasswords = false;
    std::vector<std::string> passwords;
    bool hasProtected = false;
    bool protectedFlag = false;
};

struct Plan {
    Code code = Code::format;
    bool perLevel = false;         // the request carried positional keys
    std::vector<std::string> keys; // one per level, empty when the level has none
    std::size_t missing = 0;       // first level left without a usable key
};

// A key must survive the engine's stdin protocol unchanged and stay bounded.
inline bool usable(const std::string &key) {
    if (key.size() > 1024) return false;
    for (unsigned char c : key)
        if (c == '\r' || c == '\n' || c == 0) return false;
    return true;
}

// Single key: legacy form, one secret for every encrypted level.
// Positional keys: one entry per level, in chain order.
inline Plan plan(const Request &r) {
    Plan p;
    if (r.levels == 0 || r.levels > r.maxLevels) {
        p.code = Code::limit;
        return p;
    }
    if (r.hasPassword && r.hasPasswords) return p; // ambiguous, never guessed
    if (r.hasPassword) {
        // A password only travels together with its explicit protection flag.
        if (!r.hasProtected || !r.protectedFlag) return p;
        if (!usable(r.password)) {
            p.code = Code::password;
            return p;
        }
        p.keys.assign(r.levels, r.password);
        p.code = Code::ok;
        return p;
    }
    if (r.hasPasswords) {
        if (r.hasProtected) return p; // positional keys need no extra flag
        if (r.passwords.size() != r.levels) return p;
        for (const auto &key : r.passwords)
            if (!usable(key)) {
                p.code = Code::password;
                return p;
            }
        p.perLevel = true;
        p.keys = r.passwords;
        p.code = Code::ok;
        return p;
    }
    if (r.hasProtected && r.protectedFlag) return p; // flag without a key
    p.keys.assign(r.levels, std::string());
    p.code = Code::ok;
    return p;
}

// Read side: listing, previewing, searching and unpacking a chain never
// asserts how a level is sealed, so the legacy password is accepted on its own
// (the protection flag is an edit concern) and still covers every level.
// Positional keys are the only form that can name one level's secret.
inline Plan planRead(const Request &r) {
    Plan p;
    if (r.levels == 0 || r.levels > r.maxLevels) {
        p.code = Code::limit;
        return p;
    }
    if (r.hasPassword && r.hasPasswords) return p; // ambiguous, never guessed
    if (r.hasPasswords) {
        if (r.passwords.size() != r.levels) return p;
        for (const auto &key : r.passwords)
            if (!usable(key)) {
                p.code = Code::password;
                return p;
            }
        p.perLevel = true;
        p.keys = r.passwords;
        p.code = Code::ok;
        return p;
    }
    if (r.hasPassword) {
        if (!usable(r.password)) {
            p.code = Code::password;
            return p;
        }
        p.keys.assign(r.levels, r.password);
        p.code = Code::ok;
        return p;
    }
    p.keys.assign(r.levels, std::string());
    p.code = Code::ok;
    return p;
}

// Reconcile the supplied keys with what each opened layer really shows.
// encrypted[i] must come from the entry table of level i, not from a parent.
inline Plan audit(Plan p, const std::vector<bool> &encrypted) {
    if (p.code != Code::ok) return p;
    if (encrypted.size() != p.keys.size()) {
        p.code = Code::format;
        return p;
    }
    bool anyKey = false, anyEncrypted = false;
    for (std::size_t i = 0; i < p.keys.size(); ++i) {
        anyKey = anyKey || !p.keys[i].empty();
        anyEncrypted = anyEncrypted || encrypted[i];
        if (encrypted[i] && p.keys[i].empty()) {
            p.code = Code::password;
            p.missing = i;
            return p;
        }
    }
    // A key that opens nothing stays refused instead of being dropped silently.
    if (anyKey && !anyEncrypted) {
        p.code = Code::format;
        return p;
    }
    return p;
}

// Keys to hand back to the engine when each level is re-sealed, in level order.
// A plain level always gets an empty key: inheriting a secret would turn an
// unencrypted layer into an encrypted one and silently change its shape.
inline Plan rewrap(Plan p, const std::vector<bool> &encrypted) {
    p = audit(p, encrypted);
    if (p.code != Code::ok) return p;
    for (std::size_t i = 0; i < p.keys.size(); ++i)
        if (!encrypted[i]) p.keys[i].clear();
    return p;
}

} // namespace nestedkeys