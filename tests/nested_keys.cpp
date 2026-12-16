// Per-level nested-chain key selection. No Qt, no archives, no secrets on disk.
#include "../src/nested_keys.h"
#include <iostream>
#include <string>
#include <vector>

using nestedkeys::Code;
using nestedkeys::Plan;
using nestedkeys::Request;

static int failures = 0;
static int checks = 0;

static void expect(const char *label, bool ok) {
    ++checks;
    if (!ok) {
        std::cerr << "FAIL " << label << '\n';
        ++failures;
    }
}

static Request single(std::size_t levels, std::string key, bool flag = true) {
    Request r;
    r.levels = levels;
    r.hasPassword = true;
    r.password = std::move(key);
    r.hasProtected = true;
    r.protectedFlag = flag;
    return r;
}

static Request multi(std::size_t levels, std::vector<std::string> keys) {
    Request r;
    r.levels = levels;
    r.hasPasswords = true;
    r.passwords = std::move(keys);
    return r;
}

int main() {
    const std::string a = "outer-key-0123456789", b = "mid-key-abcdef", c = "inner-key-zyxwvu";

    // 1. No secret at all: a plain chain needs no key on any level.
    {
        Request r;
        r.levels = 3;
        const Plan p = nestedkeys::plan(r);
        expect("plain code", p.code == Code::ok);
        expect("plain keys", p.keys == std::vector<std::string>(3));
        expect("plain not positional", !p.perLevel);
    }
    // 2. The protection flag alone is a malformed request, not an implicit key.
    {
        Request r;
        r.levels = 2;
        r.hasProtected = true;
        r.protectedFlag = true;
        expect("stray flag", nestedkeys::plan(r).code == Code::format);
    }
    // 3. Legacy single key covers every level and stays additive.
    {
        const Plan p = nestedkeys::plan(single(3, a));
        expect("single code", p.code == Code::ok);
        expect("single broadcast", p.keys == std::vector<std::string>(3, a));
        expect("single not positional", !p.perLevel);
    }
    // 4. A password without its protection flag, or with a false flag, is refused.
    expect("single flag off", nestedkeys::plan(single(2, a, false)).code == Code::format);
    {
        Request r = single(2, a);
        r.hasProtected = false;
        expect("single no flag", nestedkeys::plan(r).code == Code::format);
    }
    // 5. Key bytes that would break the stdin protocol or the size bound.
    expect("cr", nestedkeys::plan(single(2, "a\rb")).code == Code::password);
    expect("lf", nestedkeys::plan(single(2, "a\nb")).code == Code::password);
    expect("nul", nestedkeys::plan(single(2, std::string("a\0b", 3))).code == Code::password);
    expect("1024 ok", nestedkeys::plan(single(2, std::string(1024, 'k'))).code == Code::ok);
    expect("1025 too long", nestedkeys::plan(single(2, std::string(1025, 'k'))).code == Code::password);
    // 6. Positional keys are per level, in chain order, byte-exact.
    {
        const Plan p = nestedkeys::plan(multi(3, {a, std::string(), c}));
        expect("multi code", p.code == Code::ok);
        expect("multi order", p.keys[0] == a && p.keys[1].empty() && p.keys[2] == c);
        expect("multi positional", p.perLevel);
    }
    // 7. Cyrillic keys survive unchanged and count in bytes.
    {
        const std::string ru = "пароль-внешнего-слоя";
        const Plan p = nestedkeys::plan(multi(2, {ru, std::string()}));
        expect("utf8 code", p.code == Code::ok);
        expect("utf8 bytes", p.keys[0] == ru);
        std::string wide;
        for (int i = 0; i < 512; ++i) wide += "\xd1\x8f"; // 1024 bytes, 512 characters
        expect("utf8 fits in 1024 bytes", nestedkeys::plan(multi(2, {wide, std::string()})).code == Code::ok);
        expect("utf8 oversize", nestedkeys::plan(multi(2, {wide + "\xd1\x8f", std::string()}))
                                       .code == Code::password);
    }
    // 8. Shape mismatches are refused instead of being reinterpreted.
    expect("short list", nestedkeys::plan(multi(3, {a, b})).code == Code::format);
    expect("long list", nestedkeys::plan(multi(2, {a, b, c})).code == Code::format);
    expect("empty list", nestedkeys::plan(multi(2, {})).code == Code::format);
    {
        Request r = multi(2, {a, b});
        r.hasPassword = true;
        r.password = a;
        expect("both forms", nestedkeys::plan(r).code == Code::format);
    }
    {
        Request r = multi(2, {a, b});
        r.hasProtected = true;
        r.protectedFlag = true;
        expect("multi with flag", nestedkeys::plan(r).code == Code::format);
    }
    expect("zero levels", nestedkeys::plan(multi(0, {})).code == Code::limit);
    expect("five levels", nestedkeys::plan(single(5, a)).code == Code::limit);
    expect("one level ok", nestedkeys::plan(single(1, a)).code == Code::ok);

    // 9. Encryption is reconciled per level from the opened layers themselves.
    {
        const Plan p = nestedkeys::plan(multi(3, {a, std::string(), c}));
        expect("audit ok", nestedkeys::audit(p, {true, false, true}).code == Code::ok);
        const Plan bad = nestedkeys::audit(p, {true, true, true});
        expect("audit missing", bad.code == Code::password);
        expect("audit missing index", bad.missing == 1);
        const Plan none = nestedkeys::audit(nestedkeys::plan(multi(3, {std::string(), std::string(), c})),
                                            {false, false, false});
        expect("audit key opens nothing", none.code == Code::format);
        const Plan plain = nestedkeys::audit(nestedkeys::plan(multi(2, {std::string(), std::string()})),
                                             {false, false});
        expect("audit plain ok", plain.code == Code::ok);
        expect("audit size mismatch", nestedkeys::audit(p, {true, false}).code == Code::format);
    }
    // 10. A single key still satisfies a chain whose middle layer is the only
    //     encrypted one, and fails with no key exactly where the layer is locked.
    {
        const Plan p = nestedkeys::plan(single(3, b));
        expect("single middle ok", nestedkeys::audit(p, {false, true, false}).code == Code::ok);
        const Plan none = nestedkeys::plan([] {
            Request r;
            r.levels = 3;
            return r;
        }());
        const Plan bad = nestedkeys::audit(none, {false, true, false});
        expect("single missing middle", bad.code == Code::password && bad.missing == 1);
    }
    // 11. A plan that already failed is never repaired by audit.
    {
        Plan p = nestedkeys::plan(single(2, "x\ny"));
        const Plan same = nestedkeys::audit(p, {false, false});
        expect("audit keeps failure", same.code == Code::password);
    }
    // 12. Rewrap keys: only a layer that really is encrypted keeps its key, so a
    //     plain middle never inherits the outer secret.
    {
        const Plan p = nestedkeys::rewrap(nestedkeys::plan(single(3, a)), {true, false, true});
        expect("rewrap code", p.code == Code::ok);
        expect("rewrap drops plain level", p.keys[1].empty() && p.keys[0] == a && p.keys[2] == a);
        const Plan q = nestedkeys::rewrap(nestedkeys::plan(multi(3, {a, std::string(), c})),
                                          {true, false, true});
        expect("rewrap positional", q.code == Code::ok && q.keys[0] == a && q.keys[1].empty() && q.keys[2] == c);
        const Plan lost = nestedkeys::rewrap(nestedkeys::plan(multi(3, {a, std::string(), c})),
                                             {true, true, true});
        expect("rewrap needs every key", lost.code == Code::password && lost.missing == 1);
        const Plan plain = nestedkeys::rewrap(nestedkeys::plan(multi(2, {a, b})), {false, false});
        expect("rewrap all plain refused", plain.code == Code::format);
        const Plan all = nestedkeys::rewrap(nestedkeys::plan(single(2, a)), {false, false});
        expect("rewrap plain chain with key", all.code == Code::format);
        const Plan size = nestedkeys::rewrap(nestedkeys::plan(single(2, a)), {true});
        expect("rewrap size mismatch", size.code == Code::format);
        const Plan none = nestedkeys::rewrap(nestedkeys::plan([]{ Request r; r.levels = 2; return r; }()),
                                             {false, false});
        expect("rewrap plain chain no key", none.code == Code::ok && none.keys == std::vector<std::string>(2));
    }

    // 13. Reading a chain: the legacy password needs no protection flag, because
    //     a read never asserts how a level is sealed, and positional keys stay
    //     the only form that names one level's secret.
    {
        Request r;
        r.levels = 3;
        r.hasPassword = true;
        r.password = a;
        const Plan p = nestedkeys::planRead(r);
        expect("read single code", p.code == Code::ok);
        expect("read single broadcast", p.keys == std::vector<std::string>(3, a));
        expect("read single not positional", !p.perLevel);
        expect("read edit still wants the flag", nestedkeys::plan(r).code == Code::format);
        r.hasProtected = true;
        r.protectedFlag = false;
        expect("read ignores a false flag", nestedkeys::planRead(r).code == Code::ok);
    }
    {
        const Plan p = nestedkeys::planRead(multi(3, {a, std::string(), c}));
        expect("read positional", p.code == Code::ok && p.keys[0] == a && p.keys[1].empty() && p.keys[2] == c);
        expect("read positional flag", p.perLevel);
        expect("read short list", nestedkeys::planRead(multi(3, {a, b})).code == Code::format);
        expect("read long list", nestedkeys::planRead(multi(2, {a, b, c})).code == Code::format);
        expect("read bad bytes", nestedkeys::planRead(multi(2, {a, "x\ny"})).code == Code::password);
        Request both = multi(2, {a, b});
        both.hasPassword = true;
        both.password = a;
        expect("read both forms", nestedkeys::planRead(both).code == Code::format);
        Request plain;
        plain.levels = 2;
        const Plan q = nestedkeys::planRead(plain);
        expect("read plain", q.code == Code::ok && q.keys == std::vector<std::string>(2) && !q.perLevel);
    }
    // 14. Reading may descend deeper than an edit: eight members plus the outer
    //     file are addressed, while a ninth member stays refused.
    {
        Request r = multi(9, std::vector<std::string>(9, a));
        r.maxLevels = 9;
        expect("read nine levels", nestedkeys::planRead(r).code == Code::ok);
        r.levels = 10;
        r.passwords.push_back(a);
        expect("read ten levels", nestedkeys::planRead(r).code == Code::limit);
        Request deep;
        deep.levels = 9;
        deep.maxLevels = 9;
        const Plan p = nestedkeys::planRead(deep);
        expect("read deep plain", p.code == Code::ok && p.keys.size() == 9);
        Request editDeep;
        editDeep.levels = 5;
        expect("edit stays at four levels", nestedkeys::plan(editDeep).code == Code::limit);
    }

    if (failures) {
        std::cerr << failures << " nested_keys checks failed\n";
        return 1;
    }
    std::cout << "nested_keys: " << checks << " checks passed\n";
    return 0;
}