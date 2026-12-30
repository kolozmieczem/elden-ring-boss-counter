// Copyright (c) 2026 kolozmieczem
//
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.

// Fight tracking. No Windows or game code in here, it only gets snapshots.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>
using ms_t = int64_t;

// home: map the boss belongs to
struct BossBar {
    std::string id, label;
    std::optional<double> hp;
    std::string home;
};

struct Position {
    double x = 0, z = 0;
};

struct Snapshot {
    bool ok = false, loading = false;
    std::string save, place; // "m14_00", the whole overworld is "m60"
    int journey = 0;         // NG+
    std::optional<double> hp;
    std::optional<int64_t> deaths, runes, igt;
    std::optional<Position> pos; // metres, comparable within one place
    std::vector<BossBar> bars;
};

struct PastWin {
    ms_t time = 0;
    int64_t deaths = 0;
    ms_t when = 0;
};

struct Entry {
    std::string label, shortName;
    ms_t time = 0;
    int64_t deaths = 0;
    bool beaten = false, sure = false;
    ms_t firstSeen = 0, when = 0;
    std::vector<PastWin> earlier;
};

struct Book {
    std::map<std::string, Entry> bosses;
    std::map<std::string, std::string> alias;
    int64_t deaths = 0, igt = 0;
    int64_t correction = 0; // deaths the game doesn't know about: manual edits, scripted defeats
};

struct LastFight {
    std::string save, key, result;
    ms_t when = 0;
};

struct Data {
    std::map<std::string, Book> books;
    LastFight last;
    int view = 0;
};

struct Card {
    std::string state, label, shortName;
    ms_t time = 0, attempt = 0;
    int64_t deaths = 0;
    int wins = 0;
};

inline std::string shortName(const std::string &n) {
    auto p = n.find(", ");
    return p == std::string::npos || p < 2 ? n : n.substr(0, p);
}

class Tracker {
public:
    static constexpr ms_t MIN_FIGHT = 1200, LOST_BAR = 60000, SURE_WIN = 60000, AFTER_RUNES = 4000,
                          PHASE_GAP = 90000, LEFT_ARENA = 8000, DEATH_HOLD = 250, LATE_DEATH = 10000,
                          LATE_REWARD = 15000, MAX_STEP = 1000, SHOW_DEATH = 15000, IDLE_RUNBACK = 90000,
                          SHOW_WIN = 14000, LOST_AGGRO = 10000, REMATCH_GAP = 25000;
    static constexpr int64_t MIN_REWARD = 300;
    Data data;
    bool dirty = false;
    std::function<void(const std::string &)> log = [](const std::string &) {};
    std::string character;
    std::optional<int64_t> gameDeaths;
    int64_t owedDeaths = 0;

    explicit Tracker(Data d = {}) : data(std::move(d)) {
        if (data.view < 0 || data.view > 2) data.view = 0;
        for (auto &[z, k] : data.books)
            for (auto it = k.alias.begin(); it != k.alias.end();)
                it = k.bosses.count(it->second) ? std::next(it) : k.alias.erase(it);
        auto &o = data.last;
        auto k = data.books.find(o.save);
        if (k == data.books.end() || !k->second.bosses.count(o.key)) o = {};
        // closed while the bar was empty: treat as a win, a second phase will revert it
        else if (o.result == "zero") {
            auto &b = k->second.bosses[o.key];
            b.beaten = true;
            b.when = o.when;
            o.result = "win";
            wonOnRestart = true;
        }
    }

    int64_t totalDeaths() const {
        auto book = data.books.find(character);
        if (book == data.books.end()) return gameDeaths.value_or(0);
        const int64_t counted = gameDeaths ? *gameDeaths + owedDeaths : book->second.deaths;
        return std::max<int64_t>(0, counted + book->second.correction);
    }

    const Book *book() const {
        auto k = data.books.find(character);
        return k == data.books.end() ? nullptr : &k->second;
    }

    bool fighting() const { return fight.has_value(); }

    void step(const Snapshot &o, ms_t now) {
        ms_t dt = 0;
        if (lastWall) {
            dt = std::clamp<ms_t>(now - *lastWall, 0, MAX_STEP);
            // in-game time stands still
            if (o.ok && o.igt && igt && *igt < 3599000000) {
                ms_t d = *o.igt - *igt;
                if (d == 0)
                    idleFor += dt;
                else
                    idleFor = 0;
                if (idleFor > 600) dt = 0;
            } else
                idleFor = 0;
        }
        lastWall = now;
        if (o.igt) igt = o.igt;
        const ms_t t = clock += dt;
        if (!o.ok || o.loading) {
            onMissing(o, t, dt);
            return;
        }
        const std::string name = o.save.empty() ? nameNow : o.save;
        const bool jumped =
            o.igt && bookIgt && std::llabs(*o.igt - *bookIgt) > 60000 && missingSince.has_value();
        std::string z = character;
        if (character.empty() || name != nameNow || jumped) {
            z = name.empty() ? "?" : pickBook(name, o);
            nameNow = name;
        }
        if (o.igt && *o.igt > 0) bookIgt = o.igt;
        if (!character.empty() && z != character) {
            finish(fight && fight->hp == 0 ? "win" : "left", "character changed");
            prev.reset();
            zeroSince.reset();
            dead = false;
            gameDeaths.reset();
            owedDeaths = extraDeaths = 0;
            runes.reset();
        }
        character = z;
        if (o.igt && *o.igt > 0) data.books[z].igt = *o.igt;
        missingSince.reset();
        trackRunback(o, t);
        preNow = std::to_string(o.journey) + "|" + o.place + "|";
        if (fight && fight->sawLoading) {
            finish("win", "loading screen", true);
        }
        if (o.bars.empty() && ++ticksWithoutBars > 30)
            lastHp.clear();
        else if (!o.bars.empty())
            ticksWithoutBars = 0;
        resume(o);
        checkDeaths(o, t);
        bool reward = false;
        if (o.runes) {
            if (runes && *o.runes - *runes >= MIN_REWARD && *o.runes - *runes < 500000000) reward = true;
            runes = o.runes;
        }

        std::vector<BossBar> bars;
        const std::string pre = std::to_string(o.journey) + "|" + o.place + "|";
        if (!zeroSince)
            for (auto &p : o.bars)
                if (!p.id.empty()) {
                    BossBar q = p;
                    q.id =
                        p.home.empty() ? pre + p.id : std::to_string(o.journey) + "|" + p.home + "|" + p.id;
                    if (q.label.empty()) q.label = p.id;
                    if (q.hp) {
                        if (!std::isfinite(*q.hp))
                            q.hp.reset();
                        else
                            q.hp = std::clamp(*q.hp, 0.0, 1.0);
                    }
                    if (q.hp)
                        lastHp[q.id] = *q.hp;
                    else if (lastHp.count(q.id))
                        q.hp = lastHp[q.id];
                    bars.push_back(q);
                }
        bool alive = false;
        for (auto &p : bars)
            if (!p.hp || *p.hp > 0) alive = true;

        if (alive) {
            if (fight && fight->barGoneAt && !continues(*fight, bars, pre, t)) {
                finish(fight->hp == 0 ? "win" : "left", "another fight started", true);
                prev.reset();
            }
            if (!fight && prev && prev->result != "death" && continues(*prev, bars, pre, t)) {
                fight = std::move(prev);
                prev.reset();
                auto &r = rec(*fight);
                r.beaten = r.sure = false;
                r.when = 0;
                dirty = true;
                log("fight continues: " + r.label);
            }
            if (!fight) {
                fight.emplace();
                fight->save = z;
                fight->pre = pre;
            }
            auto &w = *fight;
            w.barGoneAt.reset();
            w.sawLoading = false;
            w.runes = false;
            w.hp = 0;
            w.here = pre;
            for (auto &p : bars) {
                if (std::find(w.ids.begin(), w.ids.end(), p.id) == w.ids.end()) {
                    w.ids.push_back(p.id);
                    if (w.key.empty())
                        w.names.push_back(p.label);
                    else {
                        log("next phase or partner: " + p.label);
                        addAliases();
                    }
                }
                w.hp = std::max(w.hp, p.hp.value_or(1));
            }
            if (!w.key.empty() && data.last.result != "fight") {
                remember("fight");
                dirty = true;
            }
            w.ms += dt;
            if (!w.key.empty()) {
                rec(w).time += dt;
                data.last.when = now;
            }
            if (w.key.empty() && w.ms >= MIN_FIGHT) openEntry();
            return;
        }
        if (fight) {
            auto &w = *fight;
            if (!bars.empty()) w.hp = 0;
            if (!w.barGoneAt) {
                w.barGoneAt = t;
                if (w.hp <= 0.02) w.hp = 0;
            }
            if (w.hp == 0 && !w.key.empty() && data.last.result == "fight") {
                remember("zero");
                dirty = true;
            }
            if (reward && w.hp == 0) w.runes = true;
            const ms_t elapsed = t - *w.barGoneAt;
            const bool elsewhere = pre != w.here;
            if (elsewhere && !w.leftAt)
                w.leftAt = t;
            else if (!elsewhere)
                w.leftAt.reset();
            if (w.hp == 0) {
                if (w.leftAt && t - *w.leftAt > LEFT_ARENA)
                    finish("win", "left the arena", true);
                else if (w.runes && elapsed > AFTER_RUNES && bars.empty())
                    finish("win", "runes awarded");
                else if (elapsed > SURE_WIN)
                    finish("win", "boss did not return");
            } else if (w.leftAt ? t - *w.leftAt > LEFT_ARENA : elapsed > LOST_BAR)
                abandon("");
        } else if (prev) {
            auto &l = *prev;
            if (reward && l.result == "death" && l.hp <= 0.02 && t - l.at < LATE_REWARD) {
                auto &r = rec(l);
                r.beaten = r.sure = true;
                r.when = now;
                l.sure = true;
                dirty = true;
                log("traded kills, win counted: " + r.label);
            }
            if (pre != l.here || l.sawLoading) {
                if (!l.leftAt) l.leftAt = t;
                if (l.result == "win" && !l.sure && t - *l.leftAt > LEFT_ARENA) {
                    l.sure = true;
                    rec(l).sure = true;
                    dirty = true;
                }
            }
        }
    }

    // shown during a fight and after a death, for as long as you are on your way back
    std::optional<Card> card() const {
        auto make = [](const Entry &e, const char *state, ms_t attempt) {
            Card c;
            c.state = state;
            c.label = e.label;
            c.shortName = e.shortName;
            c.time = e.time;
            c.deaths = e.deaths;
            c.attempt = attempt;
            c.wins = (int)e.earlier.size() + (e.beaten ? 1 : 0);
            return c;
        };
        if (fight) {
            if (fight->key.empty()) return {};
            const ms_t gone = fight->barGoneAt ? clock - *fight->barGoneAt : 0;
            if (fight->hp > 0 && gone > LOST_AGGRO) return {};
            return make(rec(*fight), gone > 2500 ? "transition" : "fight", fight->ms);
        }
        if (!prev) return {};
        const Entry &e = rec(*prev);
        const ms_t elapsed = clock - prev->at;
        if (e.beaten) return elapsed < SHOW_WIN ? std::optional<Card>(make(e, "win", 0)) : std::nullopt;
        if (prev->result != "death" || gaveUp || (!prev->sawLoading && elapsed > SHOW_DEATH)) return {};
        return make(e, "death", 0);
    }

    // refreshes the names of this character's bosses, the game language may have changed
    void rename(const std::function<std::string(int32_t)> &nameOf) {
        auto book = data.books.find(character);
        if (book == data.books.end()) return;
        for (auto &[key, e] : book->second.bosses) {
            const int id = std::atoi(key.substr(key.rfind('|') + 1).c_str());
            if (id <= 0 || e.label.find(" & ") != std::string::npos) continue;
            const std::string label = nameOf(id);
            if (label.empty() || label == e.label || label.rfind("Boss ", 0) == 0) continue;
            e.label = label;
            e.shortName = shortName(label);
            dirty = true;
        }
    }

    // edits from the book (F7)
    void adjust(const std::string &key, int died, bool toggle) {
        auto k = data.books.find(character);
        if (k == data.books.end() || !k->second.bosses.count(key)) return;
        auto &b = k->second.bosses[key];
        const int64_t before = b.deaths;
        b.deaths = std::max<int64_t>(0, b.deaths + died);
        k->second.correction += b.deaths - before;
        log("manual edit: " + b.label + (toggle ? " result" : " deaths " + std::to_string(b.deaths)));
        if (toggle && !(fight && fight->key == key)) {
            b.beaten = !b.beaten;
            b.sure = b.beaten;
            b.when = b.beaten && lastWall ? *lastWall : 0;
            if (prev && prev->key == key) prev.reset();
        }
        dirty = true;
    }

private:
    struct Fight {
        std::string save, pre, here, key, result;
        std::vector<std::string> ids, names;
        ms_t ms = 0, at = 0;
        double hp = 1;
        bool sawLoading = false, runes = false, sure = false;
        std::optional<ms_t> barGoneAt, leftAt, vanishedAt;
    };

    // sameSession: no loading screen since we started
    std::optional<Fight> fight, prev;
    std::optional<ms_t> lastWall, igt, zeroSince, missingSince, lowSince, bookIgt;
    std::string preNow, lowPlace, nameNow;
    std::optional<int64_t> runes;
    ms_t clock = 0, idleFor = 0, extraAt = 0;
    int lowTicks = 0, zeroTicks = 0, ticksWithoutBars = 0;
    std::map<std::string, double> lastHp;
    int64_t extraDeaths = 0;
    bool wonOnRestart = false, dead = false, sameSession = true;

    std::optional<Position> lastPos, deathPos;
    std::string deathPlace, posPlace;
    std::optional<double> respawnedAway, closest;
    std::optional<ms_t> closerAt;
    double lastAway = 0;
    bool gaveUp = false;

    // Once you turn away from the boss the card is gone until it attacks again.
    void trackRunback(const Snapshot &o, ms_t t) {
        if (!prev || fight || prev->result != "death" || !prev->sawLoading) {
            gaveUp = false;
            respawnedAway.reset();
            closest.reset();
            closerAt.reset();
            if (o.pos) {
                lastPos = o.pos;
                posPlace = o.place;
            }
            return;
        }
        if (gaveUp) return;
        if (!closerAt) closerAt = t;
        std::string why;
        if (o.pos && deathPos && o.place == deathPlace) {
            const double away = std::hypot(o.pos->x - deathPos->x, o.pos->z - deathPos->z);
            // the first readings after a respawn can still be the old position
            if (!respawnedAway || std::fabs(away - lastAway) > 15) respawnedAway = closest = away;
            lastAway = away;
            if (away < *closest - 2) {
                closest = away;
                closerAt = t;
            }
            if (away > *closest + std::max(25.0, *respawnedAway * 0.3))
                why = "walked away, " + std::to_string((int)away) + " m, closest was " +
                      std::to_string((int)*closest) + " m";
        }
        if (why.empty() && t - *closerAt > IDLE_RUNBACK) why = "not going back";
        if (why.empty()) return;
        gaveUp = true;
        log("card hidden: " + why);
    }

    Entry &rec(const Fight &w) { return data.books[w.save].bosses[w.key]; }

    const Entry &rec(const Fight &w) const { return data.books.at(w.save).bosses.at(w.key); }

    void remember(const std::string &result) {
        auto &w = fight ? *fight : *prev;
        data.last = {w.save, w.key, result, *lastWall};
    }

    std::string lookup(const Book &k, const std::string &id) const {
        if (k.bosses.count(id)) return id;
        auto a = k.alias.find(id);
        return a == k.alias.end() ? "" : a->second;
    }

    // does this bar belong to the previous fight? (next phase, bar flicker, boss came back)
    bool continues(const Fight &w, const std::vector<BossBar> &p, const std::string &pre, ms_t t) const {
        if (w.save != character) return false;
        const ms_t elapsed = t - w.barGoneAt.value_or(w.vanishedAt.value_or(w.at));
        bool familiar = false, isFull = true, foreign = false;
        auto bk = data.books.find(w.save);
        for (auto &q : p) {
            if (std::find(w.ids.begin(), w.ids.end(), q.id) != w.ids.end()) familiar = true;
            if (q.hp.value_or(1) < 0.97) isFull = false;
            if (bk != data.books.end() && !w.key.empty()) {
                auto a = lookup(bk->second, q.id);
                if (!a.empty() && a != w.key) foreign = true;
                if (a == w.key && q.id != w.key) familiar = familiar || w.hp == 0;
            }
        }
        if (foreign && !familiar) return false; // has its own entry already
        if (w.sawLoading || w.leftAt) return false;
        if (pre != w.here &&
            (pre.substr(0, pre.find('_')) != w.here.substr(0, w.here.find('_')) || elapsed > 30000))
            return false;
        if (w.hp > 0) return elapsed < LOST_BAR;
        if (w.sure || elapsed > PHASE_GAP) return false;
        const bool firstSeen = std::any_of(
            p.begin(), p.end(), [&](const BossBar &q) { return !w.ids.empty() && q.id == w.ids[0]; });
        if (w.runes && elapsed > REMATCH_GAP) return false;
        if (firstSeen && isFull && (w.runes || elapsed > REMATCH_GAP)) return false; // rematch
        return true;
    }

    // counter restarted in the middle of a fight
    void resume(const Snapshot &o) {
        auto &d = data.last;
        if (fight || prev || !sameSession || (d.result != "fight" && d.result != "left") ||
            d.save != character || std::llabs(*lastWall - d.when) > PHASE_GAP)
            return;
        const std::string pre = std::to_string(o.journey) + "|" + o.place + "|";
        auto &k = data.books[d.save];
        Fight w;
        bool found = false;
        for (auto &p : o.bars)
            if (!p.id.empty() && lookup(k, pre + p.id) == d.key) {
                found = true;
                w.ids.push_back(pre + p.id);
            }
        if (!found || k.bosses[d.key].beaten) return;
        w.save = d.save;
        w.pre = w.here = pre;
        w.key = d.key;
        fight = std::move(w);
        remember("fight");
        log("resuming fight: " + k.bosses[d.key].label);
    }

    // new character with an already used name: keep the old book as "name (n)"
    void splitOldBook(const std::string &z, const Snapshot &o) {
        auto k = data.books.find(z);
        if (k == data.books.end() || !o.igt || *o.igt > 180000 || *o.igt < 0 || k->second.igt < 600000)
            return;
        for (int i = 1; i < 1000; i++) {
            auto n = z + " (" + std::to_string(i) + ")";
            if (data.books.count(n)) continue;
            data.books[n] = std::move(k->second);
            data.books.erase(z);
            break;
        }
        if (data.last.save == z) data.last = {};
        prev.reset();
        dirty = true;
        log("new character: " + z);
    }

    // characters sharing a name are told apart by play time
    std::string pickBook(const std::string &name, const Snapshot &o) {
        if (!o.igt || *o.igt <= 0) return name;
        splitOldBook(name, o);
        std::string best = name;
        auto g = data.books.find(name);
        int64_t r = g == data.books.end() ? INT64_MAX : std::llabs(g->second.igt - *o.igt);
        if (g != data.books.end() && g->second.igt < 600000 && r > 600000 && r < INT64_MAX)
            r = g->second.igt ? r : 0;
        for (int i = 1; i < 100; i++) {
            auto n = name + " (" + std::to_string(i) + ")";
            auto k = data.books.find(n);
            if (k == data.books.end()) break;
            const int64_t d = std::llabs(k->second.igt - *o.igt);
            if (d < r && d < 600000) {
                r = d;
                best = n;
            }
        }
        if (best != name) log("same name, different character: " + best);
        return best;
    }

    void addAliases() {
        auto &w = *fight;
        auto &k = data.books[w.save];
        for (auto &id : w.ids)
            if (lookup(k, id).empty()) {
                k.alias[id] = w.key;
                dirty = true;
            }
    }

    static void joinNames(const std::vector<std::string> &names, std::string &full, std::string &brief) {
        std::vector<std::string> n;
        for (auto &x : names)
            if (std::find(n.begin(), n.end(), x) == n.end()) n.push_back(x);
        std::sort(n.begin(), n.end());
        std::vector<std::string> shorts;
        for (auto &x : n) {
            auto y = shortName(x);
            if (std::find(shorts.begin(), shorts.end(), y) == shorts.end()) shorts.push_back(y);
        }
        for (size_t i = 0; i < n.size(); i++) full += (i ? " & " : "") + n[i];
        for (size_t i = 0; i < shorts.size(); i++) brief += (i ? " & " : "") + shorts[i];
    }

    void openEntry() {
        auto &w = *fight;
        auto &k = data.books[w.save];
        if (!w.key.empty()) return;
        // saved before map tiles were part of the id
        for (auto &id : w.ids) {
            auto m = id.find('@');
            if (m == std::string::npos || !lookup(k, id).empty()) continue;
            auto old = k.bosses.find(id.substr(0, m));
            if (old == k.bosses.end()) continue;
            auto x = old->second;
            const auto legacy = old->first;
            k.bosses.erase(old);
            k.bosses[id] = x;
            if (data.last.key == legacy) data.last.key = id;
        }
        for (auto &id : w.ids) {
            w.key = lookup(k, id);
            if (!w.key.empty()) break;
        }
        // restarted during a phase transition
        if (w.key.empty() && !prev && sameSession && data.last.save == w.save &&
            (data.last.result == "fight" || (wonOnRestart && data.last.result == "win")) &&
            !data.last.key.empty() && std::llabs(*lastWall - data.last.when) < PHASE_GAP &&
            data.last.key.rfind(w.pre, 0) == 0 && !k.bosses[data.last.key].sure)
            w.key = data.last.key;
        if (w.key.empty()) {
            w.key = w.ids[0];
            Entry r;
            r.firstSeen = *lastWall;
            joinNames(w.names, r.label, r.shortName);
            k.bosses[w.key] = r;
        }
        auto &r = k.bosses[w.key];
        if (std::find(w.ids.begin(), w.ids.end(), w.key) != w.ids.end()) { // game language changed
            std::string a, b;
            joinNames(w.names, a, b);
            auto count = [](const std::string &s) {
                int n = 1;
                for (size_t i = 0; (i = s.find(" & ", i)) != std::string::npos; i += 3) n++;
                return n;
            };
            if (a != r.label && a.rfind("Boss ", 0) != 0 && count(a) == count(r.label)) {
                log("name: " + r.label + " -> " + a);
                r.label = a;
                r.shortName = b;
            }
        }
        if (r.beaten) {
            if (sameSession && !r.sure && data.last.key == w.key && !prev &&
                std::llabs(*lastWall - r.when) < PHASE_GAP)
                log("boss is still alive, win reverted: " + r.label);
            else {
                r.earlier.push_back({r.time, r.deaths, r.when});
                if (r.earlier.size() > 500) r.earlier.erase(r.earlier.begin());
                r.time = 0;
                r.deaths = 0;
                log("rematch: " + r.label);
            }
            r.beaten = r.sure = false;
            r.when = 0;
        }
        r.time += w.ms;
        addAliases();
        dirty = true;
        remember("fight");
        log("fight: " + r.label + " (attempt " + std::to_string(r.deaths + 1) + ")");
    }

    void finish(const std::string &result, const std::string &reason, bool sure = false) {
        if (!fight) return;
        if (fight->key.empty()) {
            if (result == "left" && fight->ms < MIN_FIGHT) {
                fight.reset();
                return;
            }
            openEntry();
        }
        auto &w = *fight;
        auto &r = rec(w);
        if (result == "win") {
            r.beaten = true;
            r.when = *lastWall;
            r.sure = w.sure = sure;
        } else if (result == "death")
            r.deaths++;
        w.result = result;
        w.at = clock;
        w.vanishedAt = w.barGoneAt;
        dirty = true;
        remember(result);
        log(result + (reason.empty() ? "" : " (" + reason + ")") + ": " + r.label + ", deaths " +
            std::to_string(r.deaths) + ", time " + std::to_string(r.time / 1000) + " s, boss hp " +
            std::to_string((int)std::lround(w.hp * 100)) + "%");
        prev = std::move(fight);
        fight.reset();
    }

    // some defeats are scripted: the game moves you on and never counts a death
    void abandon(const std::string &reason) {
        const bool tutorial = fight && fight->here.find("|m10_01|") != std::string::npos &&
                              preNow.find("|m18_00|") != std::string::npos; // Grafted Scion
        if (tutorial || (fight && lowSince && clock - *lowSince < 30000 &&
                         fight->barGoneAt.value_or(clock) - *lowSince < 20000)) {
            lowSince.reset();
            log("scripted defeat");
            fight->barGoneAt.reset();
            const bool loaded = fight->sawLoading;
            die();
            if (prev) prev->sawLoading = loaded;
            dead = false;
            if (gameDeaths) data.books[character].correction++;
            return;
        }
        finish("left", reason);
    }

    void die() {
        deathPos = lastPos;
        deathPlace = posPlace;
        data.books[character].deaths++;
        dirty = true;
        const ms_t t = clock;
        if (fight && fight->barGoneAt &&
            (fight->hp > 0 ? t - *fight->barGoneAt > LATE_DEATH
                           : fight->runes && t - *fight->barGoneAt > LATE_DEATH)) {
            finish(fight->hp == 0 ? "win" : "left", "", true);
            prev.reset();
        }
        if (fight) {
            finish("death", "");
            return;
        }
        if (prev && prev->save == character && prev->result != "death" && !prev->sawLoading &&
            !prev->leftAt && t - prev->vanishedAt.value_or(prev->at) < LATE_DEATH) {
            auto &r = rec(*prev);
            r.deaths++;
            if (prev->result != "win") {
                prev->result = "death";
                prev->at = t;
                remember("death");
            }
            log("death right after the fight: " + r.label);
        } else
            log("death outside a boss fight");
    }

    void checkDeaths(const Snapshot &o, ms_t t) {
        if (o.deaths && *o.deaths >= 0) {
            const int64_t z = *o.deaths;
            if (!gameDeaths || z < *gameDeaths || z - *gameDeaths > 5)
                owedDeaths = extraDeaths = 0;
            else if (z > *gameDeaths) {
                int64_t n = z - *gameDeaths, c = std::min(n, owedDeaths);
                owedDeaths -= c;
                for (int64_t i = 0; i < n - c; i++) {
                    die();
                    extraDeaths++;
                    extraAt = t;
                }
            }
            gameDeaths = z;
        }
        if (!o.hp || !std::isfinite(*o.hp)) return;
        lowTicks = *o.hp < 0.005 ? lowTicks + 1 : 0;
        if (lowTicks > 1 && fight) {
            lowSince = t;
            lowPlace = preNow;
        } else if (*o.hp > 0.02 && lowPlace == preNow)
            lowSince.reset();
        if (*o.hp > 0) {
            zeroSince.reset();
            dead = false;
            return;
        }
        if (!zeroSince) {
            zeroSince = t;
            zeroTicks = 0;
        }
        if (++zeroTicks < 3 || dead || t - *zeroSince < DEATH_HOLD) return;
        dead = true;
        if (extraDeaths > 0 && t - extraAt < LATE_DEATH) {
            extraDeaths = 0;
            return;
        }
        extraDeaths = 0;
        die();
        if (gameDeaths) owedDeaths++;
    }

    void onMissing(const Snapshot &o, ms_t t, ms_t dt) {
        zeroSince.reset();
        if (!missingSince) missingSince = t;
        if (o.loading) sameSession = false;
        if (fight) {
            auto &w = *fight;
            if (!w.barGoneAt) {
                w.barGoneAt = t;
                if (w.hp <= 0.02) w.hp = 0;
            }
            w.barGoneAt = *w.barGoneAt + dt; // loading does not count towards the limits
            if (o.loading) {
                w.sawLoading = true;
                if (w.hp > 0) finish("left", "loading");
            } else if (t - *missingSince > 600000)
                finish(w.hp == 0 ? "win" : "left", "no character", true);
        }
        if (o.loading && closerAt) gaveUp = true; // travelled somewhere else
        if (prev && o.loading) prev->sawLoading = true;
    }
};
