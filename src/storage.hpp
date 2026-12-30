// Copyright (c) 2026 kolozmieczem
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Results go to two files in turn, so a broken write never takes the good copy with it.
#pragma once
#include "tracker.hpp"
#include <cstdio>
#include <cstdlib>

namespace save {
inline std::string escape(const std::string &s) {
    std::string o;
    for (unsigned char c : s) {
        if (c == '\\')
            o += "\\\\";
        else if (c == '\t')
            o += "\\t";
        else if (c == '\n')
            o += "\\n";
        else if (c < 32)
            o += ' ';
        else
            o += (char)c;
    }
    return o;
}

inline std::string unescape(const std::string &s) {
    std::string o;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            char c = s[++i];
            o += c == 't' ? '\t' : c == 'n' ? '\n' : c;
        } else
            o += s[i];
    }
    return o;
}

inline uint32_t checksum(const std::string &s) {
    uint32_t h = 2166136261u;
    for (unsigned char c : s) {
        h ^= c;
        h *= 16777619u;
    }
    return h;
}

inline std::string num(int64_t n) {
    return std::to_string(n);
}

inline std::string text(const Data &d) {
    std::string o = "U\t" + num(d.view) + "\n";
    for (auto &[z, k] : d.books) {
        o += "S\t" + escape(z) + "\t" + num(k.deaths) + "\t" + num(k.igt) + "\t" + num(k.correction) + "\n";
        for (auto &[id, b] : k.bosses) {
            o += "B\t" + escape(id) + "\t" + escape(b.label) + "\t" + escape(b.shortName) + "\t" +
                 num(b.time) + "\t" + num(b.deaths) + "\t" + num(b.beaten) + "\t" + num(b.sure) + "\t" +
                 num(b.firstSeen) + "\t" + num(b.when) + "\n";
            for (auto &w : b.earlier)
                o += "W\t" + num(w.time) + "\t" + num(w.deaths) + "\t" + num(w.when) + "\n";
        }
        for (auto &[a, b] : k.alias) o += "A\t" + escape(a) + "\t" + escape(b) + "\n";
    }
    if (!d.last.key.empty())
        o += "O\t" + escape(d.last.save) + "\t" + escape(d.last.key) + "\t" + escape(d.last.result) + "\t" +
             num(d.last.when) + "\n";
    return o + "END\n";
}

inline bool parse(const std::string &s, int64_t &serial, Data &d) {
    size_t e = s.find('\n');
    if (e == std::string::npos) return false;
    long long n = 0;
    unsigned h = 0;
    if (sscanf(s.substr(0, e).c_str(), "ERBC1 %lld %x", &n, &h) != 2) return false;
    std::string t = s.substr(e + 1);
    if (checksum(t) != h || t.size() < 4 || t.substr(t.size() - 4) != "END\n") return false;
    Book *k = nullptr;
    Entry *b = nullptr;
    Data r;
    auto I = [](const std::string &x) { return std::max<int64_t>(0, strtoll(x.c_str(), nullptr, 10)); };
    for (size_t i = 0; i < t.size();) {
        size_t j = t.find('\n', i);
        std::vector<std::string> p;
        std::string l = t.substr(i, j - i);
        i = j + 1;
        for (size_t a = 0;;) {
            size_t c = l.find('\t', a);
            p.push_back(unescape(l.substr(a, c - a)));
            if (c == std::string::npos) break;
            a = c + 1;
        }
        if (p[0] == "U" && p.size() > 1)
            r.view = (int)I(p[1]);
        else if (p[0] == "S" && p.size() > 2) {
            k = &r.books[p[1]];
            k->deaths = I(p[2]);
            if (p.size() > 3) k->igt = I(p[3]);
            if (p.size() > 4) k->correction = strtoll(p[4].c_str(), nullptr, 10);
            b = nullptr;
        } else if (p[0] == "B" && k && p.size() > 9) {
            b = &k->bosses[p[1]];
            b->label = p[2];
            b->shortName = p[3];
            b->time = I(p[4]);
            b->deaths = I(p[5]);
            b->beaten = I(p[6]);
            b->sure = I(p[7]);
            b->firstSeen = I(p[8]);
            b->when = I(p[9]);
        } else if (p[0] == "W" && b && p.size() > 3)
            b->earlier.push_back({I(p[1]), I(p[2]), I(p[3])});
        else if (p[0] == "A" && k && p.size() > 2)
            k->alias[p[1]] = p[2];
        else if (p[0] == "O" && p.size() > 4)
            r.last = {p[1], p[2], p[3], I(p[4])};
    }
    serial = n;
    d = std::move(r);
    return true;
}

struct Storage {
    std::function<std::string(const std::string &)> read;
    std::function<bool(const std::string &, const std::string &)> write;
    int64_t serial = 0;
    char slot = 'a';
    int failures = 0;

    static std::string fileName(char c) { return std::string("results_") + c + ".txt"; }

    Data open() {
        int64_t na = -1, nb = -1;
        Data a, b;
        bool A = parse(read(fileName('a')), na, a), B = parse(read(fileName('b')), nb, b);
        if (!A && !B) return {};
        if (A && (!B || na >= nb)) {
            serial = na;
            slot = 'b';
            return a;
        }
        serial = nb;
        slot = 'a';
        return b;
    }

    bool store(const Data &d) {
        std::string t = text(d);
        char g[64];
        snprintf(g, sizeof g, "ERBC1 %lld %08x\n", (long long)(serial + 1), checksum(t));
        if (!write(fileName(slot), g + t)) {
            failures++;
            return false;
        }
        serial++;
        slot = slot == 'a' ? 'b' : 'a';
        failures = 0;
        return true;
    }
};
} // namespace save
