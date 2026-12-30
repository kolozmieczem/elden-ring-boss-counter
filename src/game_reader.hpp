// Copyright (c) 2026 kolozmieczem
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Reads game state (1.17.2). The game keeps running while we read, so nothing here can be trusted without a
// check.
#pragma once
#include "tracker.hpp"
#include <cstring>

struct Memory {
    virtual bool read(uint64_t addr, void *dst, size_t count) = 0;
    virtual ~Memory() = default;
};

inline std::string utf8(const char16_t *s, size_t n) {
    std::string o;
    for (size_t i = 0; i < n && s[i]; i++) {
        uint32_t c = s[i];
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < n && s[i + 1] >= 0xDC00 && s[i + 1] < 0xE000)
            c = 0x10000 + ((c - 0xD800) << 10) + (s[++i] - 0xDC00);
        else if (c >= 0xD800 && c < 0xE000)
            c = 0xFFFD;
        if (c < 32) c = ' ';
        if (c < 0x80)
            o += (char)c;
        else if (c < 0x800) {
            o += (char)(0xC0 | c >> 6);
            o += (char)(0x80 | (c & 63));
        } else if (c < 0x10000) {
            o += (char)(0xE0 | c >> 12);
            o += (char)(0x80 | (c >> 6 & 63));
            o += (char)(0x80 | (c & 63));
        } else {
            o += (char)(0xF0 | c >> 18);
            o += (char)(0x80 | (c >> 12 & 63));
            o += (char)(0x80 | (c >> 6 & 63));
            o += (char)(0x80 | (c & 63));
        }
    }
    size_t a = o.find_first_not_of(' ');
    if (a == std::string::npos) return "";
    return o.substr(a, o.find_last_not_of(' ') - a + 1);
}

class GameReader {
public:
    GameReader(Memory &p, uint64_t base) : m(p), base(base) {}

    // addresses of the static pointers
    uint64_t gameData = 0, feMan = 0, worldChr = 0, menu = 0, messages = 0;

    std::string report() const {
        char b[200];
        snprintf(b, sizeof b,
                 "GameDataMan %llx, CSFeMan %llx, WorldChrMan %llx, CSMenuMan %llx, MsgRepository %llx",
                 R(gameData), R(feMan), R(worldChr), R(menu), R(messages));
        return b;
    }

    bool ready() const { return gameData && feMan; }

    bool locate() {
        if (!sections.size() && !readHeaders()) return false;
        if (!scanned) {
            scanned = true;
            const uint64_t
                g1 = findPattern("48 8B 05 ?? ?? ?? ?? 48 85 C0 74 05 48 8B 40 58 C3 C3"),
                g2 = g1 ? 0
                        : findPattern(
                              "48 8B 05 ?? ?? ?? ?? 48 8D 4D C0 41 B8 10 00 00 00 48 8B 10 48 83 C2 1C");
            gameData = g1 ? g1 : g2;
            worldChr = findPattern("48 8B 05 ?? ?? ?? ?? 48 85 C0 74 0F 48 39 88");
            messages = findPattern("48 8B 3D ?? ?? ?? ?? 44 0F B6 30 48 85 FF 75");
            menu = findPattern("48 8B 0D ?? ?? ?? ?? 48 8B 53 08 48 8B 92 D8 00 00 00 48 83 C4 20 5B");
        }
        // RTTI lookup, works once the objects exist
        std::vector<std::pair<std::string, uint64_t *>> cls = {{".?AVCSFeManImp@CS@@", &feMan},
                                                               {".?AVWorldChrManImp@CS@@", &worldChr},
                                                               {".?AVCSMenuManImp@CS@@", &menu},
                                                               {".?AVGameDataMan@CS@@", &gameData}};
        if (!feMan || !worldConfirmed || !menuConfirmed) scanClasses(cls);
        return ready();
    }

    std::function<void(const std::string &)> log = [](const std::string &) {};

    Snapshot poll() {
        Snapshot o = pollRaw();
        char t[160];
        std::string s;
        snprintf(t, sizeof t, "screen %d%s %s, hp %s, deaths %lld", screenNow, o.ok ? "" : " no character",
                 o.place.c_str(),
                 !o.hp         ? "?"
                 : *o.hp <= 0  ? "0"
                 : *o.hp < .01 ? "low"
                               : "ok",
                 (long long)o.deaths.value_or(-1));
        s = t;
        for (auto &p : o.bars) s += ", bar " + p.id + (!p.hp ? " ?" : *p.hp > 0 ? "" : " zero");
        for (auto &[k, x] : tracks)
            if (!x.counts) s += ", stale bar from " + area((uint32_t)(k >> 32));
        if (s != lastState) {
            lastState = s;
            log("state: " + s);
        }
        return o;
    }

    Snapshot pollRaw() {
        Snapshot o;
        const uint64_t g = P(gameData);
        if (!g) return o;
        const uint64_t me = P(g + 8), sw = P(worldChr), player = sw ? P(sw + 0x1E508) : 0;
        int32_t screen = 0;
        bool hasScreen = false;
        if (menu) {
            uint64_t mm = P(menu);
            if (mm && V(mm + 0x730, screen) && screen >= 0 && screen <= 0xFFFF) hasScreen = true;
        }
        screenNow = hasScreen ? screen : -1;
        o.loading = hasScreen ? screen == 1 : false;
        const bool inMenu = hasScreen && (screen & 256);
        uint32_t u;
        if (V(g + 0xA0, u) && u > 0) o.igt = u;
        if (!me) return o;
        o.ok = worldChr ? player != 0 : (o.igt.has_value() && !inMenu);
        if (inMenu) o.ok = false;
        if (!o.ok || o.loading) seen.clear();
        if (!o.ok) {
            if (!hasScreen && worldChr) o.loading = true;
            return o;
        }
        if (V(g + 0x94, u) && u < 1000000) o.deaths = u;
        int32_t ng = 0;
        if (V(g + 0x120, ng) && ng >= 0 && ng < 1000) o.journey = ng;
        if (V(me + 0x70, u)) o.runes = u;
        char16_t nameBuf[17] = {};
        if (m.read(me + 0x9C, nameBuf, 32)) o.save = utf8(nameBuf, 16);
        int32_t hp, mx;
        if (player && readHp(player, hp, mx))
            o.hp = (double)hp / mx;
        else if (V(me + 0x10, hp) && V(me + 0x14, mx) && mx > 0 && hp >= 0 && hp <= mx * 4ll)
            o.hp = (double)hp / mx;
        uint32_t block = 0xFFFFFFFF;
        if (player && !(V(player + 0x6D0, block) && validBlock(block)) &&
            !(V(player + 0x30, block) && validBlock(block)))
            block = 0xFFFFFFFF;
        if (block != 0xFFFFFFFF) place = home(block);
        o.place = place;
        float pos[3];
        if (player && block != 0xFFFFFFFF && m.read(player + 0x6D4, pos, sizeof pos) &&
            std::isfinite(pos[0] + pos[2]) && std::fabs(pos[0]) + std::fabs(pos[2]) < 20000) {
            o.pos = {pos[0], pos[2]};
            const uint32_t map = block >> 24;
            if (map == 60 || map == 61) { // overworld tiles are 256 m wide
                o.pos->x += 256.0 * (block >> 16 & 255);
                o.pos->z += 256.0 * (block >> 8 & 255);
            }
        }
        bars(o);
        return o;
    }

    // "Boss <id>" when the game has no text for it
    std::string nameOf(int32_t id) {
        auto n = names.find(id);
        if (n != names.end()) return n->second;
        const uint64_t r = P(messages), t1 = r ? P(r + 8) : 0, tab = t1 ? P(t1) : 0;
        std::string w;
        for (int i : {428, 328, 119, 18}) {
            const uint64_t f = tab ? P(tab + 8ull * i) : 0;
            if (f && !(w = text(f, id)).empty()) break;
        }
        if (!w.empty() && w[0] != '?' && w != "[ERROR]") {
            if (names.size() > 5000) names.clear();
            names[id] = w;
            return w;
        }
        return "Boss " + std::to_string(id);
    }

private:
    Memory &m;
    uint64_t base;

    struct Section {
        uint64_t a;
        uint32_t n;
        bool code, write;
    };

    std::vector<Section> sections;
    bool scanned = false, worldConfirmed = false, menuConfirmed = false;
    std::string place;
    std::map<int32_t, std::string> names;

    struct SeenBoss {
        int32_t fmg;
        uint32_t sel, block;
        int age;
    };

    std::vector<SeenBoss> seen;

    struct BarTrack {
        std::string where;
        int32_t hp = -1;
        int misses = 0;
        bool counts = false;
    };

    std::map<uint64_t, BarTrack> tracks;
    std::map<uint64_t, int> vt;
    bool canResolve = false;
    std::string lastState;
    int32_t screenNow = 0;

    // overworld bosses repeat, so the map tile is part of the id
    static std::string ident(int32_t f, uint32_t b) {
        const uint32_t a = b >> 24;
        char t[24] = "";
        if (a == 60 || a == 61) snprintf(t, sizeof t, "@%08x", b);
        return std::to_string(f) + t;
    }

    static std::string home(uint32_t block) {
        if (!validBlock(block)) return "";
        char b[24];
        const int a = block >> 24;
        if (a >= 50 && a < 90)
            snprintf(b, sizeof b, "m%d", a);
        else
            snprintf(b, sizeof b, "m%02d_%02d", a, (int)(block >> 16 & 255));
        return b;
    }

    static std::string area(uint32_t b) {
        char t[16];
        snprintf(t, sizeof t, "m%02u", b >> 24);
        return t;
    }

    static unsigned long long R(uint64_t a) { return a; }

    template <class T> bool V(uint64_t a, T &v) {
        T x;
        if (!a || !m.read(a, &x, sizeof x)) return false;
        v = x;
        return true;
    }

    static bool isPointer(uint64_t p) { return p >= 0x10000 && p < 0x7FFFFFFF0000ull && !(p & 7); }

    uint64_t P(uint64_t a) {
        uint64_t p = 0;
        return V(a, p) && isPointer(p) ? p : 0;
    }

    static bool validBlock(uint32_t b) {
        int a = b >> 24;
        return b != 0xFFFFFFFF && a >= 10 && a < 100 && (b >> 16 & 255) < 100;
    }

    bool readHp(uint64_t chr, int32_t &hp, int32_t &mx) {
        uint64_t d = P(chr + 0x190);
        d = d ? P(d) : 0;
        return d && V(d + 0x138, hp) && V(d + 0x13C, mx) && mx > 0 && mx < 100000000 && hp >= 0 &&
               hp <= mx * 2ll;
    }

    void bars(Snapshot &o) {
        const uint64_t f = P(feMan);
        if (!f) return;

        struct {
            int32_t fmg, _p;
            uint32_t sel, block;
            int32_t dmg[4];
        } b[3];

        static_assert(sizeof b == 0x60);
        if (!m.read(f + 0x5BF0, b, sizeof b)) return;
        for (auto it = tracks.begin(); it != tracks.end();) {
            bool found = false;
            for (auto &x : b) found |= x.fmg > 0 && (((uint64_t)x.block << 32) | x.sel) == it->first;
            it = found ? std::next(it) : tracks.erase(it);
        }
        for (auto &x : b) {
            if (x.fmg <= 0 || x.sel == 0xFFFFFFFF || x.sel == 0) continue;
            BossBar p;
            p.id = ident(x.fmg, x.block);
            p.label = nameOf(x.fmg);
            p.home = home(x.block);
            int32_t hp, mx;
            const uint64_t c = findChr(x.sel, x.block);
            const bool resolved = c && readHp(c, hp, mx);
            if (resolved) {
                p.hp = std::min(1.0, (double)hp / mx);
                canResolve = true;
            }
            if (!resolved && p.label.rfind("Boss ", 0) == 0) continue;
            // the game can leave a bar behind after moving you elsewhere (Grafted Scion), ignore it until
            // that boss takes damage
            const std::string here = place.substr(0, 3);
            const bool ownArea = here.empty() || area(x.block) == here;
            const uint64_t handle = ((uint64_t)x.block << 32) | x.sel;
            const bool fresh = !tracks.count(handle);
            BarTrack &s = tracks[handle];
            if (fresh || s.where != here) {
                s.where = here;
                s.counts = ownArea || (fresh && !canResolve);
                s.hp = -1;
            }
            if (resolved) {
                s.misses = 0;
                if (ownArea || (s.hp >= 0 && hp < s.hp)) s.counts = true;
                s.hp = hp;
            } else if (canResolve && ++s.misses > 15)
                s.counts = false;
            if (!s.counts) continue;
            bool dup = false;
            for (auto &q : o.bars)
                if (q.id == p.id) {
                    dup = true;
                    if (p.hp) q.hp = std::max(q.hp.value_or(0), *p.hp);
                }
            if (!dup) o.bars.push_back(p);
            bool known = false;
            for (auto &w : seen)
                if (w.sel == x.sel && w.block == x.block) {
                    w.fmg = x.fmg;
                    w.age = 0;
                    known = true;
                }
            if (!known && seen.size() < 16) seen.push_back({x.fmg, x.sel, x.block, 0});
        }
        // the bar may vanish on the killing blow, so keep an eye on the character for 3 s
        for (size_t i = 0; i < seen.size();) {
            auto &w = seen[i];
            int32_t hp, mx;
            const std::string id = ident(w.fmg, w.block);
            bool found = false;
            for (auto &q : o.bars) found |= q.id == id;
            if (!found) {
                const uint64_t c = findChr(w.sel, w.block);
                if (c && readHp(c, hp, mx) && hp == 0) {
                    BossBar p;
                    p.id = id;
                    p.label = nameOf(w.fmg);
                    p.home = home(w.block);
                    p.hp = 0;
                    o.bars.push_back(p);
                }
            }
            if (++w.age > 30)
                seen.erase(seen.begin() + i);
            else
                i++;
        }
    }

    uint64_t findChr(uint32_t sel, uint32_t block) {
        const uint64_t s = P(worldChr);
        if (!s) return 0;
        const uint32_t container = sel >> 20 & 0xFF, idx = sel & 0xFFFFF;
        auto z = [&](uint32_t k) -> uint64_t {
            if (k >= 196) return 0;
            const uint64_t cs = P(s + 0x1DED8 + 8ull * k);
            uint32_t capacity;
            if (!cs || !V(cs + 0x10, capacity) || idx >= capacity || capacity > 100000) return 0;
            const uint64_t e = P(cs + 0x18), c = e ? P(e + 0x10ull * idx) : 0;
            uint32_t h[2];
            return c && m.read(c + 8, h, 8) && h[0] == sel && h[1] == block ? c : 0;
        };
        if (uint64_t c = z(container)) return c;
        for (uint32_t k = 0; k < 196; k++)
            if (uint64_t c = z(k)) return c;
        return 0;
    }

    std::string text(uint64_t f, int32_t id) {
        int32_t n;
        if (!V(f + 0xC, n) || n <= 0 || n > 200000) return "";
        const uint64_t off = P(f + 0x18);
        if (!off) return "";
        int32_t a = 0, b = n - 1;
        while (a <= b) {
            int32_t s = (a + b) / 2, g[4];
            if (!m.read(f + 0x28 + 16ull * s, g, 16)) return "";
            if (id < g[1])
                b = s - 1;
            else if (id > g[2])
                a = s + 1;
            else {
                uint64_t o;
                if (g[0] < 0 || !V(off + 8ull * (g[0] + (int64_t)id - g[1]), o) || !o || o > 0x10000000)
                    return "";
                char16_t t[128] = {};
                for (int i = 0; i < 127; i++) {
                    if (!m.read(f + o + 2 * i, &t[i], 2)) return "";
                    if (!t[i]) break;
                }
                return utf8(t, 127);
            }
        }
        return "";
    }

    bool readHeaders() {
        uint8_t h[0x1000];
        if (!m.read(base, h, sizeof h) || h[0] != 'M' || h[1] != 'Z') return false;
        uint32_t pe;
        memcpy(&pe, h + 0x3C, 4);
        if (pe > 0x800 || memcmp(h + pe, "PE\0", 4)) return false;
        uint16_t n, op;
        memcpy(&n, h + pe + 6, 2);
        memcpy(&op, h + pe + 20, 2);
        for (int i = 0; i < n; i++) {
            size_t s = pe + 24 + op + 40 * i;
            if (s + 40 > sizeof h) break;
            uint32_t vs, va, fl;
            memcpy(&vs, h + s + 8, 4);
            memcpy(&va, h + s + 12, 4);
            memcpy(&fl, h + s + 36, 4);
            if (vs && vs < 0x20000000)
                sections.push_back({base + va, vs, (fl & 0x20000000) != 0, (fl & 0x80000000) != 0});
        }
        return !sections.empty();
    }

    template <class F> void forEachChunk(const Section &s, size_t overlap, F f) {
        std::vector<uint8_t> b;
        for (uint64_t o = 0; o < s.n;) {
            size_t n = std::min<uint64_t>(0x100000 + overlap, s.n - o);
            b.resize(n);
            if (m.read(s.a + o, b.data(), n))
                f(s.a + o, b);
            else
                for (size_t q = 0; q < n && q < 0x100000; q += 0x1000) {
                    std::vector<uint8_t> c(std::min<size_t>(0x1000 + overlap, n - q));
                    if (m.read(s.a + o + q, c.data(), c.size()) ||
                        (c.resize(std::min<size_t>(0x1000, n - q)), m.read(s.a + o + q, c.data(), c.size())))
                        f(s.a + o + q, c);
                }
            o += 0x100000;
        }
    }

    uint64_t findPattern(const char *w) {
        std::vector<int> v;
        for (const char *c = w; *c;) {
            if (*c == ' ') {
                c++;
                continue;
            }
            v.push_back(*c == '?' ? -1 : (int)strtol(c, nullptr, 16));
            c += 2;
        }
        std::map<uint64_t, int> hits;
        for (auto &s : sections)
            if (s.code)
                forEachChunk(s, v.size(), [&](uint64_t a, std::vector<uint8_t> &b) {
                    for (size_t i = 0; i + v.size() <= b.size(); i++) {
                        if (b[i] != v[0] || b[i + 2] != v[2] || b[i + 1] != v[1]) continue;
                        bool ok = true;
                        for (size_t j = 3; ok && j < v.size(); j++) ok = v[j] < 0 || b[i + j] == v[j];
                        if (!ok) continue;
                        int32_t d;
                        memcpy(&d, &b[i + 3], 4);
                        uint64_t x = a + i + 7 + (int64_t)d;
                        for (auto &q : sections)
                            if (!q.code && x >= q.a && x < q.a + q.n) hits[x]++;
                    }
                });
        uint64_t best = 0;
        int n = 0;
        for (auto &[x, k] : hits)
            if (k > n) {
                n = k;
                best = x;
            }
        return best;
    }

    void scanClasses(std::vector<std::pair<std::string, uint64_t *>> &cls) {
        if (vt.empty()) {
            std::map<uint32_t, int> td;
            std::map<uint64_t, int> col;
            for (auto &s : sections)
                if (!s.code)
                    forEachChunk(s, 64, [&](uint64_t a, std::vector<uint8_t> &b) {
                        for (size_t i = 0; i + 32 < b.size(); i++)
                            if (b[i] == '.' && b[i + 1] == '?' && b[i + 2] == 'A')
                                for (size_t k = 0; k < cls.size(); k++)
                                    if (i + cls[k].first.size() < b.size() &&
                                        !memcmp(&b[i], cls[k].first.c_str(), cls[k].first.size() + 1))
                                        td[(uint32_t)(a + i - 16 - base)] = (int)k;
                    });
            if (td.empty()) return;
            for (auto &s : sections)
                if (!s.code)
                    forEachChunk(s, 32, [&](uint64_t a, std::vector<uint8_t> &b) {
                        for (size_t i = 0; i + 24 <= b.size(); i += 4) {
                            uint32_t q[6];
                            memcpy(q, &b[i], 24);
                            if (q[0] == 1 && q[1] == 0 && td.count(q[3]) && q[5] == (uint32_t)(a + i - base))
                                col[a + i] = td[q[3]];
                        }
                    });
            for (auto &s : sections)
                if (!s.code)
                    forEachChunk(s, 8, [&](uint64_t a, std::vector<uint8_t> &b) {
                        for (size_t i = 0; i + 8 <= b.size(); i += 8) {
                            uint64_t q;
                            memcpy(&q, &b[i], 8);
                            auto c = col.find(q);
                            if (c != col.end()) vt[a + i + 8] = c->second;
                        }
                    });
        }
        if (vt.empty()) return;
        std::vector<bool> found(cls.size());
        found[0] = feMan != 0;
        found[1] = worldConfirmed;
        found[2] = menuConfirmed;
        found[3] = gameData != 0;
        for (int i : {1, 2})
            if (!found[i] && *cls[i].second) {
                uint64_t o = P(*cls[i].second), v = 0;
                if (o && V(o, v) && vt.count(v) && vt[v] == i) {
                    found[i] = true;
                    (i == 1 ? worldConfirmed : menuConfirmed) = true;
                }
            }
        for (auto &s : sections)
            if (s.write && !s.code)
                forEachChunk(s, 8, [&](uint64_t a, std::vector<uint8_t> &b) {
                    for (size_t i = 0; i + 8 <= b.size(); i += 8) {
                        uint64_t q, v;
                        memcpy(&q, &b[i], 8);
                        if (!isPointer(q) || (q >= base && q < base + 0x10000000)) continue;
                        if (!V(q, v)) continue;
                        auto c = vt.find(v);
                        if (c == vt.end() || found[c->second]) continue;
                        found[c->second] = true;
                        *cls[c->second].second = a + i;
                        if (cls[c->second].second == &worldChr) worldConfirmed = true;
                        if (cls[c->second].second == &menu) menuConfirmed = true;
                    }
                });
    }
};
